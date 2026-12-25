// RFC 0046 §8: a pool that runs what it is given on its threads and returns a
// future. The task has one owner, and is moved into the queue; what the
// callable captured is read from its type, in each instance of `submit`, and an
// error in one says which it is.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -Xclang -verify %s
// RUN: not %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -DCASE=1 %s 2>&1 | FileCheck %s --check-prefix=SENT
// RUN: not %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -DCASE=2 %s 2>&1 | FileCheck %s --check-prefix=SENT
// RUN: not %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -DCASE=3 %s 2>&1 | FileCheck %s --check-prefix=SENT
// RUN: not %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -DCASE=4 %s 2>&1 | FileCheck %s --check-prefix=SENT
// RUN: not %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -DCASE=5 %s 2>&1 | FileCheck %s --check-prefix=SHARED
// expected-no-diagnostics
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

class Pool {
public:
  explicit Pool(int threads) { for (int i = 0; i < threads; ++i) workers_.emplace_back([this] { run(); }); }
  Pool(const Pool &) = delete;
  Pool &operator=(const Pool &) = delete;
  ~Pool() { { const std::lock_guard lock(mu_); stop_ = true; } ready_.notify_all(); }
  template <typename F> auto submit(F f) -> std::future<decltype(f())> {
    std::packaged_task<decltype(f())()> task(std::move(f));
    auto result = task.get_future();
    { const std::lock_guard lock(mu_); jobs_.emplace_back(std::move(task)); }
    ready_.notify_one();
    return result;
  }
  template <typename F> auto promised(F f) -> std::future<decltype(f())> {
    std::promise<decltype(f())> promise;
    auto result = promise.get_future();
    { const std::lock_guard lock(mu_); jobs_.emplace_back([promise = std::move(promise), f = std::move(f)]() mutable { promise.set_value(f()); }); }
    ready_.notify_one();
    return result;
  }
#ifdef __cpp_lib_move_only_function
  std::deque<std::move_only_function<void()>> others_;
  template <typename F> auto other(F f) -> std::future<decltype(f())> {
    std::packaged_task<decltype(f())()> task(std::move(f));
    auto result = task.get_future();
    const std::lock_guard lock(mu_);
    others_.push_back(std::move_only_function<void()>(std::move(task)));
    return result;
  }
#endif

private:
  void run() {
    for (;;) {
      std::packaged_task<void()> job;
      {
        std::unique_lock lock(mu_);
        ready_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
        if (jobs_.empty())
          return;
        job = std::move(jobs_.front());
        jobs_.pop_front();
      }
      job();
    }
  }
  std::mutex mu_;
  std::condition_variable ready_;
  std::deque<std::packaged_task<void()>> jobs_;
  bool stop_ = false;
  std::vector<std::jthread> workers_;
};
int number(Pool &p, int i) { return p.submit([i] { return i * i; }).get() + p.promised([i] { return i; }).get(); }
int owned(Pool &p, std::string s) { auto f = p.submit([s = std::move(s)] { return (int)s.size(); }); return f.get(); }
std::size_t each(Pool &p, const std::vector<std::string> &names) {
  std::vector<std::future<std::size_t>> all;
  for (const std::string &name : names)
    all.push_back(p.submit([name] { return name.size(); }));
  std::size_t total = 0;
  for (std::future<std::size_t> &one : all)
    total += one.get();
  return total;
}

#if CASE == 1
std::future<int> no(Pool &p) { int x = 1; return p.submit([&x] { return x; }); }
#elif CASE == 2
std::future<int> no(Pool &p, std::string_view v) { return p.submit([v] { return (int)v.size(); }); }
#elif CASE == 3
int no(Pool &p) { auto n = std::make_shared<int>(1); auto f = p.submit([n] { return *n; }); *n = 2; return f.get(); }
#elif CASE == 4
std::future<int> no(Pool &p, int *q) { return p.submit([q] { return *q; }); }
#elif CASE == 5
// The form for a `std::function`, which copies: the task is shared.
class Shared {
public:
  template <typename F> auto submit(F f) -> std::future<decltype(f())> {
    auto task = std::make_shared<std::packaged_task<decltype(f())()>>(std::move(f));
    auto result = task->get_future();
    const std::lock_guard lock(mu_);
    jobs_.push_back([task] { (*task)(); });
    return result;
  }
private:
  std::mutex mu_; std::deque<std::function<void()>> jobs_;
};
int no(Shared &p) { return p.submit([] { return 1; }).get(); }
#endif
// SENT: 'std::move(task)' is stored in 'this->jobs_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]
// SENT: cxx-pool.cpp:[[#]]:[[#]]: note: in 'Pool::submit<(lambda at {{.*}}cxx-pool.cpp:[[#]]:[[#]])>', which this makes
// SHARED: 'task' is reached through a 'std::shared_ptr', and 'get_future' may change what it owns [weavec-safe:owner-path]
// SHARED: note: 'std::packaged_task<int ()>' has one owner: keep it in a local, and move it into the one callable that uses it
// SHARED: 'task' is a 'std::shared_ptr<std::packaged_task<int ()>>', which does not say what it captured, and is handed to a thread [weavec-safe:thread-send]
// SHARED: what is returned may hold a borrow of 'task', and its type 'std::future<int>' does not show it [weavec-safe:escape]
