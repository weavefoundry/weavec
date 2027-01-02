---
title: Coroutines
description: How Safe C++ checks coroutines when they compile, and the task, scope, channel and generator types that come with WeaveC.
lead: A coroutine that outlives what it was given is an error when it compiles. WeaveC checks your coroutines as it checks references, and comes with task and generator types.
keywords:
  [
    coroutine,
    co_await,
    co_yield,
    async,
    generator,
    'weavec::task',
    'weavec::scope',
    'weavec::channel',
    'weavec::race',
    'weavec::semaphore',
    select,
  ]
---

<!-- since 0.26.0 -->

Version %VERSION% does not accept coroutines in Safe C++, and does not have the two headers.

<!-- /since -->

## A task

`<weavec/task.h>` has what a program needs to do several things at a time in one thread. A function that returns a `weavec::task<T>` is a coroutine: it may use `co_await`, and gives its result with `co_return`.

```cpp accepted
#include <weavec/task.h>
using namespace std::chrono_literals;

weavec::task<std::string> fetch(std::string_view name) {
  co_await weavec::sleep_for(10ms);  // stands for a request
  co_return "<" + std::string(name) + ">";
}

weavec::task<std::size_t> total(std::span<const std::string> names) {
  std::vector<weavec::task<std::string>> pages;
  for (const std::string &name : names)
    pages.push_back(fetch(name));
  std::size_t size = 0;
  for (const std::string &page : co_await weavec::all(std::move(pages)))
    size += page.size();
  co_return size;
}

int main() {
  const std::vector<std::string> names{"a", "b", "c"};
  std::printf("%zu\n", weavec::run(total(names)));
}
```

A task starts when it is awaited, and `weavec::run` runs the first one. All of it is in the thread that called `run`, so tasks need no locks: another one runs only while this one waits at a `co_await`.

## What a task uses must outlive it

A coroutine does not copy what it takes by reference or as a view. In most C++ that is the bug to look for. Here the task is a _view_ of its arguments, so the usual rules find it:

```cpp rejected escape
#include <weavec/task.h>

weavec::task<std::size_t> measure(std::string_view text) {
  co_await weavec::yield();
  co_return text.size();
}

weavec::task<std::size_t> greeting() {
  const std::string text = "hello";
  return measure(text);  // `text` ends here, and the task does not
}
```

Awaiting it where it is made keeps `text` for as long as the task runs:

```cpp accepted
#include <weavec/task.h>

weavec::task<std::size_t> measure(std::string_view text) {
  co_await weavec::yield();
  co_return text.size();
}

weavec::task<std::size_t> greeting() {
  const std::string text = "hello";
  co_return co_await measure(text);
}
```

You do not need a rule against reference parameters in coroutines. Take a `std::string_view` where a function would, and take a value if the task goes on after its caller.

## Others run at `co_await`

While a task waits, another may change what both can reach. A reference into that ends at the `co_await`:

```cpp rejected stale-borrow
#include <weavec/task.h>

struct Session {
  std::vector<std::string> lines;
};

weavec::task<std::size_t> first(Session &session) {
  const std::string &line = session.lines.front();
  co_await weavec::yield();  // another task may clear `lines`
  co_return line.size();
}
```

Take it again after the `co_await`, or copy it before:

```cpp accepted
#include <weavec/task.h>

struct Session {
  std::vector<std::string> lines;
};

weavec::task<std::size_t> first(Session &session) {
  const std::string line = session.lines.front();
  co_await weavec::yield();
  co_return line.size();
}
```

What nobody else can reach stays: locals, parameters taken by value, and what a view parameter looks at.

| A reference into                                                  | After a `co_await`                                      |
| ----------------------------------------------------------------- | ------------------------------------------------------- |
| A local, or a parameter taken by value                            | Still good                                              |
| What a `std::string_view` or `std::span<const T>` parameter shows | Still good: who runs the task keeps it                  |
| What a `T &` or `const T &` parameter, or `this`, refers to       | Ended                                                   |
| The object of a `std::shared_ptr` that is a local                 | Still good, and a reference into what it owns has ended |

A `const std::vector<std::string> &` parameter is in the third row: `const` says that this task changes nothing, and not that no other does. `std::span<const std::string>` says both.

## Tasks beside each other

A `weavec::scope` runs tasks beside the one that made it, and ends them when it ends. What they use has to outlive the scope, so declare it first:

```cpp accepted
#include <weavec/task.h>

weavec::task<void> count(int &hits, int times) {
  for (int i = 0; i < times; ++i) {
    co_await weavec::yield();
    ++hits;
  }
}

weavec::task<int> both() {
  int hits = 0;
  weavec::scope tasks;
  tasks.spawn(count(hits, 3));
  tasks.spawn(count(hits, 4));
  co_await tasks.join();
  co_return hits;
}
```

`weavec::spawn` starts one that nothing waits for. It may still run when its caller has returned, so it takes only tasks that own what they use:

```cpp rejected escape
#include <weavec/task.h>

weavec::task<void> save(const std::string &text) {
  co_await weavec::yield();
  std::puts(text.c_str());
}

weavec::task<void> handle(std::string text) {
  weavec::spawn(save(text));
  co_return;
}
```

`save` should take a `std::string`, and `handle` give it `std::move(text)`.

A function that starts tasks in its caller's scope says that it keeps what they use, with `WEAVEC_ESCAPES`. The caller's scope then uses it until the scope is joined or ends:

```cpp accepted
#include <weavec/task.h>

weavec::task<void> count(int &hits, int times) {
  for (int i = 0; i < times; ++i) {
    co_await weavec::yield();
    ++hits;
  }
}

void start(weavec::scope &tasks, int &WEAVEC_ESCAPES hits) {
  tasks.spawn(count(hits, 3));
  tasks.spawn(count(hits, 4));
}

weavec::task<int> both() {
  int hits = 0;
  weavec::scope tasks;
  start(tasks, hits);
  co_await tasks.join();
  co_return hits;
}
```

The rest of the header:

| Call                                | Gives                                                                              |
| ----------------------------------- | ---------------------------------------------------------------------------------- |
| `co_await all(a, b)`                | A tuple of what each gave. They run beside each other. A `std::vector` works too.  |
| `co_await with_timeout(time, task)` | A `std::optional`, empty if the task was not done in time. The task is then ended. |
| `co_await race(a, b)`               | A `std::variant` of what the first one gave. The others are ended.                 |
| `co_await sleep_for(time)`          | Nothing, after that time.                                                          |
| `co_await yield()`                  | Nothing, after the other tasks had a turn.                                         |
| `co_await readable(fd)`             | Nothing, when the file or socket can be read. `writable(fd)` is the other one.     |
| `scope::join`, `scope::end`         | `join` waits for all of its tasks. `end` ends those that are not done.             |

`all`, `race` and `with_timeout` take tasks and anything else that waits: `queue.receive()`, `stopping.wait()`, `sleep_for(time)`, `limit.acquire()` or `scope.join()`.

`race` is what other libraries call `select`. Given a `std::vector` of tasks, it gives the index of the first and its value.

To end a task is to destroy it where it waits: its locals are destroyed as at a `return`, and what it was waiting for ends with it.

## State that tasks share

A class whose member functions are coroutines may keep a scope as a member. Its tasks use `this`, and end with it. Such a class must not be copied or moved, and a member `weavec::scope` sees to that:

```cpp accepted
#include <weavec/task.h>

class Room {
public:
  void enter(std::string name) { tasks_.spawn(greet(std::move(name))); }
  weavec::task<std::vector<std::string>> close() {
    co_await tasks_.join();
    co_return log_;
  }

private:
  weavec::task<void> greet(std::string name) {
    co_await weavec::yield();
    log_.push_back("hello, " + name);
  }
  std::vector<std::string> log_;
  weavec::scope tasks_;  // last, so that its tasks end before `log_` does
};
```

For state with several owners, pass a `std::shared_ptr<weavec::cell<T>>` by value. To hand values from one task to another, use a `weavec::channel<T>`:

```cpp accepted
#include <weavec/task.h>

weavec::task<void> produce(const weavec::channel<int> &to) {
  for (int i = 0; i != 3; ++i)
    co_await to.send(i);
  to.close();
}

weavec::task<int> consume(const weavec::channel<int> &from) {
  int total = 0;
  while (const std::optional<int> next = co_await from.receive())
    total += *next;
  co_return total;
}

weavec::task<int> pipeline() {
  weavec::channel<int> numbers(8);
  weavec::scope tasks;
  tasks.spawn(produce(numbers));
  co_return co_await consume(numbers);
}
```

Two more things tasks wait for:

| Type                | What it does                                                                                                                               |
| ------------------- | ------------------------------------------------------------------------------------------------------------------------------------------ |
| `weavec::event`     | `co_await stop.wait()` goes on once a task has called `stop.set()`. `notify()` wakes only the tasks that are waiting.                      |
| `weavec::semaphore` | `const weavec::semaphore::permit one = co_await limit.acquire();` waits for one of the permits, and gives it back at the end of its scope. |

A channel also has `try_send` and `try_receive`, which do not wait. A `receive` that is ended by a timeout or a `race` loses no value: it stays in the channel, or goes to the next receiver.

This one stops when it is told to, whatever it waits for:

```cpp accepted
#include <weavec/task.h>

weavec::task<int> serve(const weavec::channel<int> &work, const weavec::event &stop) {
  int done = 0;
  while (true) {
    auto next = co_await weavec::race(work.receive(), stop.wait());
    const std::optional<int> *job = std::get_if<0>(&next);
    if (job == nullptr || !*job)
      co_return done;  // told to stop, or the channel is closed
    done += **job;
  }
}
```

## Loops over shared state

A range-based `for` over something other tasks can change does not go on after a `co_await`. Collect what the loop needs first:

```cpp accepted
#include <weavec/task.h>

struct Chat {
  std::map<std::string, std::shared_ptr<weavec::channel<std::string>>> members;
};

weavec::task<void> say(Chat &chat, std::string line) {
  std::vector<std::shared_ptr<weavec::channel<std::string>>> to;
  for (const auto &[name, member] : chat.members)
    to.push_back(member);
  for (const auto &member : to)
    co_await member->send(line);
}
```

## Generators

`<weavec/generator.h>` has `weavec::generator<T>`, for C++20. A generator runs a step at a time, when its caller asks for the next value.

```cpp accepted
#include <weavec/generator.h>

weavec::generator<std::string_view> words(std::string_view text) {
  while (!text.empty()) {
    const std::size_t end = text.find(' ');
    co_yield text.substr(0, end);
    if (end == std::string_view::npos)
      co_return;
    text.remove_prefix(end + 1);
  }
}

std::vector<std::string_view> split(std::string_view text) {
  std::vector<std::string_view> all;
  for (std::string_view word : words(text))
    all.push_back(word);
  return all;
}
```

The words point into `text`, as they would if `split` had made them itself. A reference to the value that a generator gave ends at the next step, so copy a `std::string` that you want to keep.

## Threads

A task stays in the thread that made it. Its type does not say what it holds, so handing one to a thread is [`thread-send`](/reference/rules/thread-send/). Give the thread the values the task is made from, and call `weavec::run` there. A server with several threads runs a `weavec::run` in each.

A lock's guard may not be alive at a `co_await` ([`lock-held`](/reference/rules/lock-held/)): the next task to run in the thread may want the same lock.

## Your own coroutine types

The rules know a task by its shape, not by its name. Any class with a `promise_type` that keeps the `std::coroutine_handle`, and destroys it in its destructor, is checked the same way, `std::generator` included. The class itself, its promise and its awaitables are [`WEAVEC_GUARDED`](/reference/annotations/), because safe code may not call `resume`, `destroy` or `done` ([`raw-owner`](/reference/rules/raw-owner/)). A function of such a library that takes a task says what becomes of it, unless it returns another one:

- `void spawn(task<void> WEAVEC_ESCAPES t)` if the task may go on after the call;
- `int run(task<int> WEAVEC_BORROWED t)` if it has ended by then.

A coroutine that returns nothing that owns it, a "fire and forget" type, is [`not-modeled`](/reference/rules/not-modeled/). Return a task, and `spawn` it.
