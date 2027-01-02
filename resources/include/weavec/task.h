//===- weavec/task.h - Coroutines that wait, in one thread ------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// `weavec::task<T>`: what a coroutine returns that may wait (RFC 0073), and
// what it waits for: another task, time, a file descriptor, a channel.
//
//   weavec::task<std::string> fetch(std::string name) {
//     co_await weavec::sleep_for(std::chrono::milliseconds(10));
//     co_return "<" + name + ">";
//   }
//   weavec::task<int> total(const std::vector<std::string> &names) {
//     std::vector<weavec::task<std::string>> each;
//     for (const std::string &name : names)
//       each.push_back(fetch(name));
//     int size = 0;
//     for (const std::string &page : co_await weavec::all(std::move(each)))
//       size += static_cast<int>(page.size());
//     co_return size;
//   }
//   int main() { return weavec::run(total({"a", "b"})) == 6 ? 0 : 1; }
//
// A task owns its coroutine, which runs when it is awaited, and is destroyed
// with the task, wherever it waits. It is a borrow of what the coroutine was
// given: what that refers to outlives the task, or it does not compile.
//
//   run(t)              runs `t`, and what it starts, until `t` is done
//   spawn(t)            starts `t` beside the caller; ends with `run`
//   scope               starts tasks, and ends them where it ends
//   all(...)            awaits several, together: tasks, or what else waits
//   race(...)           awaits several, until the first is done
//   with_timeout(d, t)  awaits `t`, or gives up on it
//   sleep_for(d), sleep_until(t), yield()
//   readable(fd), writable(fd)
//   channel<T>          a queue between tasks
//   event               what tasks wait for until another says it happened
//   semaphore           lets so many tasks do something at once
//
// Everything runs in the thread that called `run`, one task at a time: another
// one runs only where a task waits. An exception leaves through `co_await`,
// `scope::join` or `run`.
//
// The header is plain C++20 and has the same behavior with every compiler. (GCC
// needs `-O2` for a loop of a great many awaits that never wait: without it,
// each takes some of the stack.)
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_TASK_H
#define WEAVEC_TASK_H

#include <weavec.h>

#include <algorithm>
#include <chrono>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <deque>
#include <exception>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#if __has_include(<poll.h>)
#include <poll.h>

#include <cerrno>
#include <system_error>
#define WEAVEC_TASK_POLL_ 1
#else
#include <thread>
#define WEAVEC_TASK_POLL_ 0
#endif

/* WeaveC reports the message. */
#if defined(__has_builtin)
#if __has_builtin(__builtin_verbose_trap)
#define WEAVEC_TASK_STOP_(MESSAGE) __builtin_verbose_trap("weavec", MESSAGE)
#endif
#endif
#ifndef WEAVEC_TASK_STOP_
#include <cstdlib>
#define WEAVEC_TASK_STOP_(MESSAGE) ::std::abort()
#endif

/* What owns all it holds, as far as its users see. */
#if defined(__has_cpp_attribute)
#if __has_cpp_attribute(gsl::Owner)
#define WEAVEC_TASK_OWNER_ [[gsl::Owner]]
#endif
#endif
#ifndef WEAVEC_TASK_OWNER_
#define WEAVEC_TASK_OWNER_
#endif

/* What refers to what it was made from: to a channel, an event or a scope. */
#if defined(__has_cpp_attribute)
#if __has_cpp_attribute(gsl::Pointer)
#define WEAVEC_TASK_VIEW_ [[gsl::Pointer]]
#endif
#endif
#ifndef WEAVEC_TASK_VIEW_
#define WEAVEC_TASK_VIEW_
#endif

namespace weavec {

template <class T = void>
class task;
class scope;

namespace task_detail {

using clock = std::chrono::steady_clock;

/// A link in a ring, which leaves the ring when it is destroyed.
class link {
public:
  link() noexcept = default;
  link(const link &) = delete;
  link &operator=(const link &) = delete;
  ~link() { leave(); }

  [[nodiscard]] bool alone() const noexcept { return after == this; }
  void leave() noexcept {
    before->after = after;
    after->before = before;
    before = after = this;
  }
  /// Puts `other` last in the ring that starts here.
  void append(link &other) noexcept {
    other.leave();
    other.before = before;
    other.after = this;
    before->after = &other;
    before = &other;
  }
  [[nodiscard]] link *first() const noexcept { return after; }

private:
  link *before = this;
  link *after = this;
};

/// What `run`, `spawn` or a scope started: a task, with all it awaits.
struct strand {
  strand() = default;
  strand(const strand &) = delete;
  strand &operator=(const strand &) = delete;
  ~strand() {
    if (running)
      WEAVEC_TASK_STOP_("a weavec::task destroyed the scope or the task that "
                        "it runs in");
  }
  bool running = false;
  /// What is called with `whom` when it has run to its end.
  void (*over)(void *) = nullptr;
  void *whom = nullptr;
};

class loop;
class timer;

/// A coroutine that waits, in the ring of what it waits for. It is a part of
/// the coroutine's frame, so that it leaves the ring if that is destroyed.
class WEAVEC_TASK_OWNER_ waiter : public link {
public:
  waiter() = default;
  /// What waits for nothing yet may be moved to where it does.
  waiter(waiter &&other) noexcept {
    if (!other.alone())
      WEAVEC_TASK_STOP_("what a weavec::task waits for is moved");
  }
  waiter &operator=(waiter &&) = delete;
  ~waiter() = default;
  /// The coroutine that is running waits here.
  inline void suspend(std::coroutine_handle<> what);
  /// It goes on when those that are ready before it have.
  inline void wake() noexcept;

private:
  friend class loop;
  std::coroutine_handle<> coroutine;
  strand *of = nullptr;
  loop *in = nullptr;
};

/// What runs the tasks of one call of `run`.
class loop {
public:
  loop() noexcept : outer(std::exchange(current, this)) {}
  loop(const loop &) = delete;
  loop &operator=(const loop &) = delete;
  inline ~loop();

  [[nodiscard]] static loop &here() {
    if (current == nullptr)
      WEAVEC_TASK_STOP_("a weavec::task waits outside weavec::run");
    return *current;
  }

  using timers = std::multimap<clock::time_point, timer *>;

  /// Starts `what`, as `as`, when it is its turn.
  void start(waiter &with, std::coroutine_handle<> what, strand &as) {
    with.coroutine = what;
    with.of = &as;
    with.in = this;
    ready.append(with);
  }

  /// Runs what is ready, or waits until something is.
  void step() {
    link turn;
    while (!ready.alone())
      turn.append(*ready.first());
    const bool idle = turn.alone();
    while (!turn.alone())
      resume(static_cast<waiter &>(*turn.first()));
    wait(idle && ready.alone());
  }

private:
  friend class waiter;
  friend class timer;
#if WEAVEC_TASK_POLL_
  friend class ready_file;
#endif

  void resume(waiter &next) {
    next.leave();
    strand &as = *next.of;
    strand *const was = std::exchange(active, &as);
    as.running = true;
    next.coroutine.resume();
    as.running = false;
    active = was;
    // (Which may destroy it, and what it was given.)
    if (as.over != nullptr)
      as.over(as.whom);
  }

  /// Wakes what waited for time or a file; `idle`: there is nothing else.
  void wait(bool idle) {
    int most = 0;
    if (idle) {
      if (times.empty() && files.alone())
        WEAVEC_TASK_STOP_("every weavec::task waits for another");
      most = -1;
      if (!times.empty()) {
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(
            times.begin()->first - clock::now());
        most = static_cast<int>(
            std::clamp<std::chrono::milliseconds::rep>(left.count(), 0, 60000));
      }
    }
    look(most);
    if (times.empty())
      return;
    const clock::time_point now = clock::now();
    while (!times.empty() && times.begin()->first <= now)
      ring();
  }
  /// The first timer's time came.
  inline void ring();
#if WEAVEC_TASK_POLL_
  inline void look(int most);
  std::vector<pollfd> asked;
#else
  static void look(int most) {
    if (most > 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(most));
  }
#endif

  link ready;
  link files;
  timers times;
  strand *active = nullptr;
  loop *outer;
  static inline thread_local loop *current = nullptr;
};

inline void waiter::suspend(std::coroutine_handle<> what) {
  loop &now = loop::here();
  if (now.active == nullptr)
    WEAVEC_TASK_STOP_("a weavec::task waits outside weavec::run");
  coroutine = what;
  of = now.active;
  in = &now;
}

inline void waiter::wake() noexcept {
  // (A scope or a channel may outlive the `run` that something waits in.)
  const loop *each = loop::current;
  while (each != nullptr && each != in)
    each = each->outer;
  if (each == nullptr)
    WEAVEC_TASK_STOP_("what a weavec::task waits for came after weavec::run");
  in->ready.append(*this);
}

/// Wakes a coroutine at a time.
class WEAVEC_TASK_OWNER_ timer {
public:
  timer() = default;
  timer(timer &&other) noexcept {
    if (other.in != nullptr)
      WEAVEC_TASK_STOP_("what a weavec::task waits for is moved");
  }
  timer(const timer &) = delete;
  timer &operator=(const timer &) = delete;
  ~timer() { cancel(); }

  void start(clock::time_point time, waiter &whom) {
    wakes = &whom;
    loop &now = loop::here();
    at = now.times.emplace(time, this);
    in = &now;
  }
  void cancel() noexcept {
    if (in != nullptr)
      in->times.erase(at);
    in = nullptr;
  }

private:
  friend class loop;
  waiter *wakes = nullptr;
  loop *in = nullptr;
  loop::timers::iterator at;
};

inline loop::~loop() {
  for (const auto &each : times)
    each.second->in = nullptr;
  current = outer;
}

inline void loop::ring() {
  timer &next = *times.begin()->second;
  next.cancel();
  next.wakes->wake();
}

/// Waits until a time.
class WEAVEC_TASK_OWNER_ sleeper {
public:
  explicit sleeper(clock::time_point time) noexcept : until(time) {}
  [[nodiscard]] bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> what) {
    wait.suspend(what);
    alarm.start(until, wait);
  }
  void await_resume() const noexcept {}

private:
  clock::time_point until;
  waiter wait;
  timer alarm;
};

/// Lets the others that are ready run.
class WEAVEC_TASK_OWNER_ yielder {
public:
  yielder() = default;
  [[nodiscard]] bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> what) {
    wait.suspend(what);
    wait.wake();
  }
  void await_resume() const noexcept {}

private:
  waiter wait;
};

#if WEAVEC_TASK_POLL_
/// Waits until a file descriptor can be read or written.
class WEAVEC_TASK_OWNER_ ready_file : private waiter {
public:
  ready_file(int file, short events) noexcept : fd(file), what(events) {}
  [[nodiscard]] bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> coroutine) {
    suspend(coroutine);
    loop::here().files.append(*this);
  }
  void await_resume() const noexcept {}

private:
  friend class loop;
  int fd;
  short what;
};

inline void loop::look(int most) {
  if (files.alone()) {
    if (most > 0)
      ::poll(nullptr, 0, most);
    return;
  }
  asked.clear();
  for (link *each = files.first(); each != &files; each = each->first()) {
    const auto &file =
        static_cast<const ready_file &>(static_cast<const waiter &>(*each));
    asked.push_back({.fd = file.fd, .events = file.what, .revents = 0});
  }
  const int found =
      ::poll(asked.data(), static_cast<nfds_t>(asked.size()), most);
  if (found < 0 && errno != EINTR)
    throw std::system_error(errno, std::generic_category(), "poll");
  if (found <= 0)
    return;
  link *each = files.first();
  for (const pollfd &file : asked) {
    link *const next = each->first();
    if (file.revents != 0)
      static_cast<waiter &>(*each).wake();
    each = next;
  }
}
#endif

/// What every task's coroutine has: who goes on when it is done.
class promise_base {
public:
  promise_base() = default;
  promise_base(const promise_base &) = delete;
  promise_base &operator=(const promise_base &) = delete;
  ~promise_base() = default;

  class last {
  public:
    [[nodiscard]] bool await_ready() const noexcept { return false; }
    template <class Promise>
    [[nodiscard]] std::coroutine_handle<>
    await_suspend(std::coroutine_handle<Promise> done) const noexcept {
      promise_base &promise = done.promise();
      if (promise.next)
        return promise.next;
      if (promise.tell != nullptr)
        promise.tell(promise.whom);
      return std::noop_coroutine();
    }
    void await_resume() const noexcept {}
  };
  [[nodiscard]] std::suspend_always initial_suspend() const noexcept {
    return {};
  }
  [[nodiscard]] last final_suspend() const noexcept { return {}; }
  void unhandled_exception() noexcept { error = std::current_exception(); }

  /// The coroutine that awaits this one.
  std::coroutine_handle<> next;
  /// Else, what is called with `whom` when it is done.
  void (*tell)(void *) = nullptr;
  void *whom = nullptr;
  std::exception_ptr error;
};

template <class T>
class promise : public promise_base {
public:
  [[nodiscard]] task<T> get_return_object() noexcept;
  template <class From = T>
    requires std::convertible_to<From &&, T>
  void return_value(From &&from) {
    value.emplace(std::forward<From>(from));
  }
  [[nodiscard]] T take() {
    if (error)
      std::rethrow_exception(std::exchange(error, nullptr));
    return *std::move(value);
  }

private:
  std::optional<T> value;
};

template <>
class promise<void> : public promise_base {
public:
  [[nodiscard]] inline task<void> get_return_object() noexcept;
  void return_void() const noexcept {}
  void take() {
    if (error)
      std::rethrow_exception(std::exchange(error, nullptr));
  }
};

/// Gives this file the coroutine of a task.
struct access {
  template <class T>
  [[nodiscard]] static auto coroutine(const task<T> &of) noexcept {
    return of.handle;
  }
  /// Throws what a task that `spawn` started ended with.
  static inline void check(scope &beside);
  /// The first task in `beside` that is done ends the others.
  static inline void first(scope &beside) noexcept;
};

} // namespace task_detail

template <class T>
class [[nodiscard]] task {
  static_assert(!std::is_reference_v<T>,
                "a weavec::task gives a value: return a copy, or what the "
                "caller can find the object by");

public:
  using promise_type = task_detail::promise<T>;

  task(task &&other) noexcept : handle(std::exchange(other.handle, nullptr)) {}
  task &operator=(task &&other) noexcept {
    if (this != &other) {
      if (handle)
        handle.destroy();
      handle = std::exchange(other.handle, nullptr);
    }
    return *this;
  }
  task(const task &) = delete;
  task &operator=(const task &) = delete;
  ~task() {
    if (handle)
      handle.destroy();
  }

  [[nodiscard]] bool await_ready() const noexcept { return false; }
  /// It starts here.
  [[nodiscard]] std::coroutine_handle<>
  await_suspend(std::coroutine_handle<> by) const {
    if (!handle || handle.promise().next || handle.done())
      WEAVEC_TASK_STOP_("a weavec::task is awaited twice, or was moved away");
    handle.promise().next = by;
    return handle;
  }
  T await_resume() const { return handle.promise().take(); }

private:
  friend promise_type;
  friend task_detail::access;
  explicit task(std::coroutine_handle<promise_type> from) noexcept
      : handle(from) {}
  std::coroutine_handle<promise_type> handle;
};

namespace task_detail {
template <class T>
task<T> promise<T>::get_return_object() noexcept {
  return task<T>(std::coroutine_handle<promise>::from_promise(*this));
}
inline task<void> promise<void>::get_return_object() noexcept {
  return task<void>(std::coroutine_handle<promise>::from_promise(*this));
}
} // namespace task_detail

/// Lets the other tasks run for a time.
[[nodiscard]] inline task_detail::sleeper
sleep_until(std::chrono::steady_clock::time_point time) {
  return task_detail::sleeper(time);
}
template <class Rep, class Period>
[[nodiscard]] task_detail::sleeper
sleep_for(std::chrono::duration<Rep, Period> time) {
  return sleep_until(task_detail::clock::now() +
                     std::chrono::ceil<task_detail::clock::duration>(time));
}
/// Lets the other tasks run that are ready.
[[nodiscard]] inline task_detail::yielder yield() {
  return {};
}

#if WEAVEC_TASK_POLL_
/// Until `fd` can be read, or its other end is closed.
[[nodiscard]] inline task_detail::ready_file readable(int fd) {
  return {fd, POLLIN};
}
/// Until `fd` can be written, or its other end is closed.
[[nodiscard]] inline task_detail::ready_file writable(int fd) {
  return {fd, POLLOUT};
}
#endif

/// Tasks that run beside each other, and end where the scope does: those that
/// are not done yet are destroyed, wherever they wait.
///
///   weavec::scope all;
///   for (const std::string &name : names)
///     all.spawn(serve(name));
///   co_await all.join();
class scope {
public:
  scope() = default;
  scope(const scope &) = delete;
  scope &operator=(const scope &) = delete;
  ~scope() { end(); }

  /// Starts `what`: it runs when the caller waits, and is destroyed when it is
  /// done.
  void spawn(task<void> WEAVEC_ESCAPES what) {
    children.emplace_back(std::move(what), *this);
    child &made = children.back();
    made.self = std::prev(children.end());
    task_detail::loop::here().start(
        made.first, task_detail::access::coroutine(made.work), made.as);
  }

  /// How many are not done yet.
  [[nodiscard]] std::size_t running() const noexcept { return children.size(); }

  /// Destroys those that are not done yet.
  void end() noexcept {
    // (The last first.)
    while (!children.empty())
      children.pop_back();
  }

  class WEAVEC_TASK_VIEW_ joiner final {
  public:
    joiner(joiner &&other) noexcept = default;
    joiner(const joiner &) = delete;
    joiner &operator=(const joiner &) = delete;
    ~joiner() { leave(); }
    [[nodiscard]] bool await_ready() const noexcept {
      return of.children.empty() || of.error;
    }
    void await_suspend(std::coroutine_handle<> what) {
      if (of.waits != nullptr)
        WEAVEC_TASK_STOP_("a weavec::scope is joined twice at once");
      wait.suspend(what);
      of.waits = &wait;
      if (until)
        alarm.start(*until, wait);
    }
    bool await_resume() {
      leave();
      if (of.error) {
        of.end();
        std::rethrow_exception(std::exchange(of.error, nullptr));
      }
      return of.children.empty();
    }

  private:
    friend class scope;
    explicit joiner(
        scope &from,
        std::optional<task_detail::clock::time_point> time = {}) noexcept
        : of(from), until(time) {}
    void leave() noexcept {
      if (of.waits == &wait)
        of.waits = nullptr;
    }
    scope &of;
    std::optional<task_detail::clock::time_point> until;
    task_detail::waiter wait;
    task_detail::timer alarm;
  };
  /// Until all are done. An exception that one ends with ends the others, and
  /// is thrown here.
  [[nodiscard]] joiner join() { return joiner(*this); }
  /// The same, for no longer than `time`: whether all are done.
  template <class Rep, class Period>
  [[nodiscard]] joiner join_for(std::chrono::duration<Rep, Period> time) {
    return joiner(*this,
                  task_detail::clock::now() +
                      std::chrono::ceil<task_detail::clock::duration>(time));
  }

private:
  friend struct task_detail::access;
  struct child {
    child(task<void> what, scope &by) : work(std::move(what)), in(by) {
      const auto of = task_detail::access::coroutine(work);
      if (!of || of.promise().next || of.done())
        WEAVEC_TASK_STOP_("a weavec::task that was moved away is started");
      of.promise().tell = [](void *self) {
        static_cast<child *>(self)->done();
      };
      of.promise().whom = this;
    }
    void done() {
      const std::exception_ptr &thrown =
          task_detail::access::coroutine(work).promise().error;
      if (thrown && !in.error)
        in.error = thrown;
      as.whom = this;
      as.over = [](void *self) { static_cast<child *>(self)->leave(); };
    }
    /// (What the task was given goes with it, and may own the scope.)
    void leave() {
      std::list<child> gone;
      if (in.only)
        gone.swap(in.children);
      else
        gone.splice(gone.begin(), in.children, self);
      if (in.waits != nullptr && (in.children.empty() || in.error))
        in.waits->wake();
    }
    task<void> work;
    scope &in;
    std::list<child>::iterator self;
    task_detail::waiter first;
    // (Last, so that it is looked at before anything goes.)
    task_detail::strand as;
  };

  std::list<child> children;
  task_detail::waiter *waits = nullptr;
  std::exception_ptr error;
  /// The first that is done ends the others.
  bool only = false;
};

namespace task_detail {
inline void access::check(scope &beside) {
  if (beside.error)
    std::rethrow_exception(std::exchange(beside.error, nullptr));
}
inline void access::first(scope &beside) noexcept {
  beside.only = true;
}
/// The tasks that `spawn` started in the `run` that is running.
struct access_scope {
  static inline thread_local scope *beside = nullptr;
};
} // namespace task_detail

/// Starts `what` beside the caller, which does not wait for it. It is destroyed
/// when `run` is done, if it is not; an exception that it ends with ends
/// `run`.
inline void spawn(task<void> WEAVEC_ESCAPES what) {
  if (task_detail::access_scope::beside == nullptr)
    WEAVEC_TASK_STOP_("weavec::spawn is called outside weavec::run");
  task_detail::access_scope::beside->spawn(std::move(what));
}

/// Runs `what`, and what it starts, until it is done.
template <class T>
T run(task<T> WEAVEC_BORROWED what) {
  task_detail::loop here;
  const task<T> work(std::move(what));
  scope beside;
  struct outer {
    explicit outer(scope &now)
        : was(std::exchange(task_detail::access_scope::beside, &now)) {}
    outer(const outer &) = delete;
    outer &operator=(const outer &) = delete;
    ~outer() { task_detail::access_scope::beside = was; }
    scope *was;
  } const restore(beside);
  bool done = false;
  const auto of = task_detail::access::coroutine(work);
  if (!of || of.promise().next || of.done())
    WEAVEC_TASK_STOP_("a weavec::task that was moved away is run");
  of.promise().tell = [](void *to) { *static_cast<bool *>(to) = true; };
  of.promise().whom = &done;
  task_detail::waiter first;
  task_detail::strand as;
  here.start(first, of, as);
  while (!done) {
    here.step();
    task_detail::access::check(beside);
  }
  return of.promise().take();
}

namespace task_detail {
template <class T>
using kept = std::conditional_t<std::is_void_v<T>, std::monostate, T>;

/// A task, or what else a function here gives to wait for: `sleep_for(d)`, a
/// channel's `receive()`, an event's `wait()`.
template <class What>
concept awaitable = requires(What &what) {
  { what.await_ready() } -> std::convertible_to<bool>;
  what.await_resume();
};
/// What awaiting it gives.
template <awaitable What>
using given = decltype(std::declval<What &>().await_resume());

template <awaitable What>
task<void> into(What what, std::optional<kept<given<What>>> &to) {
  if constexpr (std::is_void_v<given<What>>) {
    co_await std::move(what);
    to.emplace();
  } else {
    to.emplace(co_await std::move(what));
  }
}
/// The one of `each` that has a value.
template <class Won, class... T, std::size_t... Index>
void take_first(Won &won, std::tuple<std::optional<T>...> &each,
                std::index_sequence<Index...>) {
  const auto take =
      [&]<std::size_t At>(std::integral_constant<std::size_t, At>) {
        if (std::optional<std::tuple_element_t<At, std::tuple<T...>>> &one =
                std::get<At>(each);
            one && !won)
          won.emplace(std::in_place_index<At>, *std::move(one));
      };
  (take(std::integral_constant<std::size_t, Index>()), ...);
}
} // namespace task_detail

/// Awaits all of `what`, which run beside each other, and gives what each gave.
template <class T>
task<std::vector<T>> all(std::vector<task<T>> what) {
  std::vector<std::optional<T>> each(what.size());
  scope beside;
  for (std::size_t i = 0; i != what.size(); ++i)
    beside.spawn(task_detail::into(std::move(what[i]), each[i]));
  co_await beside.join();
  std::vector<T> values;
  values.reserve(each.size());
  for (std::optional<T> &value : each)
    values.push_back(*std::move(value));
  co_return values;
}
inline task<void> all(std::vector<task<void>> what) {
  scope beside;
  for (task<void> &each : what)
    beside.spawn(std::move(each));
  co_await beside.join();
}
/// The same, of tasks of several types (`std::monostate` for a `task<void>`):
/// `auto [page, size] = co_await weavec::all(fetch(url), measure(file));`.
template <task_detail::awaitable... What>
  requires(sizeof...(What) > 1)
task<std::tuple<task_detail::kept<task_detail::given<What>>...>>
all(What... what) {
  std::tuple<std::optional<task_detail::kept<task_detail::given<What>>>...>
      each;
  scope beside;
  std::apply(
      [&](auto &...to) {
        (beside.spawn(task_detail::into(std::move(what), to)), ...);
      },
      each);
  co_await beside.join();
  co_return std::apply(
      [](auto &...value) {
        return std::tuple<task_detail::kept<task_detail::given<What>>...>(
            *std::move(value)...);
      },
      each);
}

/// Awaits the first of `what` that is done, and destroys the others where they
/// wait: `index()` of the result says which it was.
///
///   const auto got = co_await weavec::race(read_line(in), stop.wait());
///   if (got.index() == 0)
///     std::cout << std::get<0>(got);
///
/// No other ends as well: a task that waits for a channel's next value beside
/// one that is done leaves the value there.
template <task_detail::awaitable... What>
  requires(sizeof...(What) > 1)
task<std::variant<task_detail::kept<task_detail::given<What>>...>>
race(What... what) {
  std::tuple<std::optional<task_detail::kept<task_detail::given<What>>>...>
      each;
  scope beside;
  task_detail::access::first(beside);
  std::apply(
      [&](auto &...to) {
        (beside.spawn(task_detail::into(std::move(what), to)), ...);
      },
      each);
  co_await beside.join();
  std::optional<std::variant<task_detail::kept<task_detail::given<What>>...>>
      won;
  task_detail::take_first(won, each, std::index_sequence_for<What...>());
  co_return *std::move(won);
}
/// The same, of tasks of one type: which was the first, and what it gave.
template <class T>
  requires(!std::is_void_v<T>)
task<std::pair<std::size_t, T>> race(std::vector<task<T>> what) {
  std::vector<std::optional<T>> each(what.size());
  scope beside;
  task_detail::access::first(beside);
  for (std::size_t i = 0; i != what.size(); ++i)
    beside.spawn(task_detail::into(std::move(what[i]), each[i]));
  co_await beside.join();
  std::size_t won = 0;
  while (won != each.size() && !each[won])
    ++won;
  if (won == each.size())
    WEAVEC_TASK_STOP_("a weavec::race of no tasks");
  co_return std::pair<std::size_t, T>(won, *std::move(each[won]));
}

/// Awaits `what` for no longer than `time`; then it is destroyed, and there is
/// no value.
template <class Rep, class Period, task_detail::awaitable What>
  requires(!std::is_void_v<task_detail::given<What>>)
task<std::optional<task_detail::given<What>>>
with_timeout(std::chrono::duration<Rep, Period> time, What what) {
  std::optional<task_detail::given<What>> value;
  scope one;
  one.spawn(task_detail::into(std::move(what), value));
  co_await one.join_for(time);
  one.end();
  co_return std::move(value);
}
/// Whether it was done in time.
template <class Rep, class Period, task_detail::awaitable What>
  requires std::is_void_v<task_detail::given<What>>
task<bool> with_timeout(std::chrono::duration<Rep, Period> time, What what) {
  std::optional<std::monostate> done;
  scope one;
  one.spawn(task_detail::into(std::move(what), done));
  co_return co_await one.join_for(time);
}

/// A queue between tasks: `send` waits while it holds `room` values, `receive`
/// while it holds none.
///
///   weavec::task<void> produce(const weavec::channel<int> &to) {
///     for (int i = 0; i != 3; ++i)
///       co_await to.send(i);
///     to.close();
///   }
///   weavec::task<int> sum(const weavec::channel<int> &from) {
///     int total = 0;
///     while (const std::optional<int> n = co_await from.receive())
///       total += *n;
///     co_return total;
///   }
///
/// Its functions are `const`, so that tasks share one by reference or by a
/// `std::shared_ptr`. It hands out no reference to what it holds. A task that
/// is destroyed while it receives loses nothing: the value is the next one's.
template <class T>
class channel {
public:
  explicit channel(std::size_t room = 1) : most(room) {}
  channel(const channel &) = delete;
  channel &operator=(const channel &) = delete;
  ~channel() { close(); }

  class WEAVEC_TASK_VIEW_ sender final : private task_detail::waiter {
  public:
    [[nodiscard]] bool await_ready() {
      if (of->closed)
        return true;
      if (of->receivers.alone() && of->values.size() >= of->most)
        return false;
      of->put(*std::move(value));
      sent = true;
      return true;
    }
    void await_suspend(std::coroutine_handle<> what) {
      suspend(what);
      of->senders.append(*this);
    }
    bool await_resume() const noexcept { return sent; }

  private:
    friend class channel;
    sender(const channel &to, T what) : of(&to), value(std::move(what)) {}
    const channel *of;
    std::optional<T> value;
    bool sent = false;
  };

  class WEAVEC_TASK_VIEW_ receiver final : private task_detail::waiter {
  public:
    receiver(receiver &&other) noexcept
        : of(other.of), value(std::exchange(other.value, std::nullopt)) {}
    receiver(const receiver &) = delete;
    receiver &operator=(const receiver &) = delete;
    ~receiver() {
      if (value)
        of->back(*std::move(value));
    }
    [[nodiscard]] bool await_ready() {
      value = of->take();
      return value.has_value() || of->closed;
    }
    void await_suspend(std::coroutine_handle<> what) {
      suspend(what);
      of->receivers.append(*this);
    }
    [[nodiscard]] std::optional<T> await_resume() {
      return std::exchange(value, std::nullopt);
    }

  private:
    friend class channel;
    explicit receiver(const channel &from) noexcept : of(&from) {}
    const channel *of;
    std::optional<T> value;
  };

  /// Whether the channel was open.
  sender send(T value) const { return sender(*this, std::move(value)); }
  /// The next value; none when the channel is closed and empty.
  [[nodiscard]] receiver receive() const { return receiver(*this); }

  /// The same, of a function that does not wait: false when it is closed or
  /// full, and `value` is given up.
  [[nodiscard]] bool try_send(T value) const {
    if (closed || (receivers.alone() && values.size() >= most))
      return false;
    put(std::move(value));
    return true;
  }
  /// The next value, if there is one now.
  [[nodiscard]] std::optional<T> try_receive() const { return take(); }

  /// Nothing more is sent. What it holds can still be received.
  void close() const noexcept {
    closed = true;
    while (!senders.alone())
      static_cast<sender &>(
          static_cast<task_detail::waiter &>(*senders.first()))
          .wake();
    while (!receivers.alone())
      static_cast<receiver &>(
          static_cast<task_detail::waiter &>(*receivers.first()))
          .wake();
  }
  [[nodiscard]] bool is_closed() const noexcept { return closed; }
  /// How many values it holds.
  [[nodiscard]] std::size_t size() const noexcept { return values.size(); }

private:
  void put(T value) const {
    if (receivers.alone()) {
      values.push_back(std::move(value));
      return;
    }
    auto &to = static_cast<receiver &>(
        static_cast<task_detail::waiter &>(*receivers.first()));
    to.value.emplace(std::move(value));
    to.wake();
  }
  /// `value` was taken for a task that is no more: it is the next again.
  void back(T value) const {
    if (receivers.alone())
      values.push_front(std::move(value));
    else
      put(std::move(value));
  }
  [[nodiscard]] std::optional<T> take() const {
    std::optional<T> value;
    if (!values.empty()) {
      value.emplace(std::move(values.front()));
      values.pop_front();
    }
    if (senders.alone())
      return value;
    // (There is room for one more.)
    auto &from = static_cast<sender &>(
        static_cast<task_detail::waiter &>(*senders.first()));
    if (value)
      values.push_back(*std::move(from.value));
    else
      value = std::move(from.value);
    from.sent = true;
    from.wake();
    return value;
  }

  std::size_t most;
  mutable std::deque<T> values;
  mutable task_detail::link senders;
  mutable task_detail::link receivers;
  mutable bool closed = false;
};

/// Something that happens: tasks wait until another task, or a function that is
/// no coroutine, says that it did.
///
///   while (jobs.empty())
///     co_await more.wait();    // elsewhere: jobs.push_back(job);
///                              //            more.notify();
///
/// Its functions are `const`, as a channel's are.
class event {
public:
  event() = default;
  event(const event &) = delete;
  event &operator=(const event &) = delete;
  ~event() { notify(); }

  class WEAVEC_TASK_VIEW_ waiting final : private task_detail::waiter {
  public:
    [[nodiscard]] bool await_ready() const noexcept { return of->happened; }
    void await_suspend(std::coroutine_handle<> what) {
      suspend(what);
      of->waits.append(*this);
    }
    static void await_resume() noexcept {}

  private:
    friend class event;
    explicit waiting(const event &from) noexcept : of(&from) {}
    const event *of;
  };

  /// Until it happens; not at all if it is set.
  [[nodiscard]] waiting wait() const { return waiting(*this); }
  /// It happened, for those that wait now.
  void notify() const noexcept {
    while (!waits.alone())
      static_cast<task_detail::waiter &>(*waits.first()).wake();
  }
  /// It happened, for those that wait later too, until `reset`.
  void set() const noexcept {
    happened = true;
    notify();
  }
  void reset() const noexcept { happened = false; }
  [[nodiscard]] bool is_set() const noexcept { return happened; }

private:
  mutable task_detail::link waits;
  mutable bool happened = false;
};

/// Lets so many tasks do something at once: each has a permit while it does,
/// and gives it back where that is destroyed.
///
///   const weavec::semaphore::permit one = co_await connections.acquire();
///
/// Those that wait get theirs in their order.
class semaphore {
  struct state {
    std::size_t left = 0;
    task_detail::link waits;
  };

public:
  explicit semaphore(std::size_t permits) : of(std::make_shared<state>()) {
    of->left = permits;
  }

  class WEAVEC_TASK_OWNER_ permit {
  public:
    permit(permit &&other) noexcept = default;
    permit &operator=(permit &&other) noexcept {
      if (this != &other) {
        release();
        of = std::move(other.of);
      }
      return *this;
    }
    ~permit() { release(); }
    /// Gives it back before that.
    void release() noexcept {
      if (const std::shared_ptr<state> was = std::exchange(of, nullptr))
        give(*was);
    }

  private:
    friend class semaphore;
    explicit permit(std::shared_ptr<state> from) noexcept
        : of(std::move(from)) {}
    std::shared_ptr<state> of;
  };

  class WEAVEC_TASK_OWNER_ acquiring : private task_detail::waiter {
  public:
    acquiring(acquiring &&other) noexcept
        : of(std::move(other.of)), has(std::exchange(other.has, false)) {}
    acquiring(const acquiring &) = delete;
    acquiring &operator=(const acquiring &) = delete;
    ~acquiring() {
      if (has)
        give(*of);
    }
    [[nodiscard]] bool await_ready() noexcept {
      has = take(*of);
      return has;
    }
    void await_suspend(std::coroutine_handle<> what) {
      suspend(what);
      of->waits.append(*this);
    }
    [[nodiscard]] permit await_resume() noexcept {
      has = false;
      return permit(std::move(of));
    }

  private:
    friend class semaphore;
    explicit acquiring(std::shared_ptr<state> from) noexcept
        : of(std::move(from)) {}
    std::shared_ptr<state> of;
    bool has = false;
  };

  /// Waits until there is a permit.
  [[nodiscard]] acquiring acquire() const { return acquiring(of); }
  /// One, if there is one now.
  [[nodiscard]] std::optional<permit> try_acquire() const {
    if (!take(*of))
      return std::nullopt;
    return permit(of);
  }
  /// How many are left.
  [[nodiscard]] std::size_t available() const noexcept { return of->left; }

private:
  [[nodiscard]] static bool take(state &of) noexcept {
    if (of.left == 0 || !of.waits.alone())
      return false;
    --of.left;
    return true;
  }
  static void give(state &of) noexcept {
    if (of.waits.alone()) {
      ++of.left;
      return;
    }
    auto &next = static_cast<acquiring &>(
        static_cast<task_detail::waiter &>(*of.waits.first()));
    next.has = true;
    next.wake();
  }
  std::shared_ptr<state> of;
};

} // namespace weavec

#undef WEAVEC_TASK_STOP_
#undef WEAVEC_TASK_OWNER_
#undef WEAVEC_TASK_VIEW_
#undef WEAVEC_TASK_POLL_

#endif // WEAVEC_TASK_H
