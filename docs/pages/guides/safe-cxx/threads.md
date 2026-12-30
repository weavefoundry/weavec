---
title: Threads
description: How Safe C++ rules out data races when it compiles, what may be passed to a std::jthread, and examples of queues, locks, pools and snapshots.
lead: Safe C++ rules out data races when it compiles. It decides from the types of what threads share, so there is nothing left to check when the program runs.
keywords: [data race, mutex, 'std::thread', atomic, WEAVEC_SENDS]
---

## What can cross

Every rule about threads comes down to two questions about a type.

**Can it be handed to another thread?** Yes, if it owns what it holds: a `std::string`, a `std::vector` of them, a `std::unique_ptr<Job>`. No, if it holds a pointer or a view into something that stays behind. A `std::unique_ptr<Job>` can hold any class derived from `Job`, so each one that the file defines has to be sendable too. A type that can be handed over is _sendable_.

**Can two threads use one at the same time?** Yes, if it is an atomic, a mutex, a condition variable, or a class with a `std::mutex` that guards everything else in it. A type that two threads can use is _shareable_. What the mutex guards has to own its data: an index of `std::string_view` makes the whole class unfit to share, and the error does not say which member is to blame. A `const` object that really never changes will do as well. A `std::recursive_mutex` is a lock too, but a call of your own code while it is held may change what it guards, so copy what you need before the call.

**What if a pointer names a base class?** The object may be of a class derived from it, so every derived class in the file has to pass as well. A `mutable` cache with no lock in one of them is enough to refuse a `std::shared_ptr<const Shape>`; the note names the class. A class that is `final` is judged alone.

From those follow the rules:

| What you do                              | What it has to be                                   | Otherwise                                        |
| ---------------------------------------- | --------------------------------------------------- | ------------------------------------------------ |
| Pass something to a thread by value      | Sendable                                            | [`thread-send`](/reference/rules/thread-send/)   |
| Let a thread use something by reference  | Shareable, or `const` and never changed             | [`thread-share`](/reference/rules/thread-share/) |
| Lend a plain local to one thread         | Not used by anyone else until that thread has ended | [`thread-lent`](/reference/rules/thread-lent/)   |
| Use a member of a class that has a mutex | Done while the lock is held                         | [`lock-held`](/reference/rules/lock-held/)       |
| Have a global                            | Shareable, `const` or `thread_local`                | [`thread-share`](/reference/rules/thread-share/) |

This is rejected, because two threads would change `hits` at once:

```cpp rejected thread-lent
int count_twice() {
  int hits = 0;
  std::jthread a([&hits] { ++hits; });
  std::jthread b([&hits] { ++hits; });
  a.join();
  b.join();
  return hits;
}
```

The simplest thing that works is an atomic:

```cpp accepted
int count_in_parallel(int per_thread) {
  std::atomic<int> count{0};
  {
    std::jthread a([&count, per_thread] {
      for (int i = 0; i < per_thread; ++i)
        ++count;
    });
    std::jthread b([&count, per_thread] {
      for (int i = 0; i < per_thread; ++i)
        ++count;
    });
  }
  return count.load();
}
```

## Give each task its own data

A task that receives its input by value, and returns its result through a future, shares nothing:

```cpp accepted
std::size_t longest(std::vector<std::string> lines) {
  std::size_t best = 0;
  for (const std::string &line : lines)
    best = std::max(best, line.size());
  return best;
}

std::size_t longest_of_all(std::vector<std::vector<std::string>> batches) {
  std::vector<std::future<std::size_t>> results;
  for (std::vector<std::string> &batch : batches)
    results.push_back(
        std::async(std::launch::async, longest, std::move(batch)));
  std::size_t best = 0;
  for (std::future<std::size_t> &result : results)
    best = std::max(best, result.get());
  return best;
}
```

## Lend a local, a parameter or a member

A `const` local can be read by any number of threads. One that is not `const` can be lent to one thread, and is yours again when that thread has ended. Threads that each write their own element of a vector are fine too, as long as each uses the index of the loop that started it.

```cpp accepted
long sum_in_parallel(const std::vector<int> &data) {
  std::vector<long> parts(4);
  {
    std::vector<std::jthread> workers;
    for (int i = 0; i < 4; ++i)
      workers.emplace_back([&data, &parts, i] {
        for (std::size_t k = static_cast<std::size_t>(i); k < data.size();
             k += 4)
          parts[static_cast<std::size_t>(i)] += data[k];
      });
  }                                         // every worker is joined here
  long total = 0;
  for (const long part : parts)
    total += part;
  return total;
}

std::size_t count_words(const std::string &text) {
  std::size_t words = 0;
  {
    std::jthread counter([&words, &text] {
      bool in = false;
      for (const char c : text) {
        if (c != ' ' && !in)
          ++words;
        in = c != ' ';
      }
    });
  }  // 'words' is the function's again
  return words;
}
```

Each thread may have an element of its own. A range-based `for` lends one at each turn:

```cpp accepted
struct Tile {
  std::vector<int> pixels;
};
void render(Tile &tile);

void render_all(std::vector<Tile> &tiles) {
  std::vector<std::jthread> team;
  for (Tile &tile : tiles) {
    tile.pixels.clear();  // before the thread starts
    team.emplace_back([&tile] { render(tile); });
  }
}
```

A helper that takes a lambda is a template, and the lambda's body says what its threads may do:

```cpp accepted
template <class T, class F>
void for_each_parallel(std::vector<T> &items, F f) {
  std::vector<std::jthread> team;
  for (T &item : items)
    team.emplace_back([&f, &item] { f(item); });
}

std::size_t shorten(std::vector<std::string> &names, std::size_t most) {
  std::atomic<std::size_t> cut = 0;
  for_each_parallel(names, [&cut, most](std::string &name) {
    if (name.size() > most) {
      cut += name.size() - most;
      name.resize(most);
    }
  });
  return cut;
}
```

With a plain `std::size_t cut`, the error is at `&cut` in `shorten`. The lambda may change its own argument, atomics, and structs whose lock it takes. An index that a helper gives its lambda says nothing about the threads, so a lambda that writes `items[i]` is an error too: hand out the elements, as here.

### Run a loop in several threads

`<weavec/parallel.h>` has the helpers that most programs need, so that you write only the lambda:

```cpp accepted
#include <weavec/parallel.h>

struct Image {
  std::vector<unsigned char> pixels;
};

double mean(const Image &image) {
  if (image.pixels.empty())
    return 0;
  long sum = 0;
  for (unsigned char pixel : image.pixels)
    sum += pixel;
  return static_cast<double>(sum) / static_cast<double>(image.pixels.size());
}

double brighten(std::vector<Image> &images, int by) {
  weavec::parallel_for_each(images, [by](Image &image) {
    for (unsigned char &pixel : image.pixels)
      pixel = static_cast<unsigned char>(std::min(pixel + by, 255));
  });
  const std::vector<double> means = weavec::parallel_map(images, mean);
  return weavec::parallel_reduce(means, 0.0, std::identity());
}
```

| Function                                 | What it does                                                      |
| ---------------------------------------- | ----------------------------------------------------------------- |
| `parallel_for_each(range, f)`            | `f(item)` for each element, which `f` may change                  |
| `parallel_map(range, f)`                 | A `std::vector` of the results of `f(item)`, in order             |
| `parallel_reduce(range, start, f, join)` | The results of `f(item)`, joined in order with `+` or with `join` |
| `parallel_chunks(range, size, f)`        | `f(part)`, a `std::span`, for each part of `size` elements        |
| `parallel_sort(range, less)`             | Sorts the range                                                   |
| `parallel_for(count, f)`                 | `f(i)` for each `i` below `count`, for work that only reads       |
| `parallel_invoke(f, g)`                  | `f()` and `g()` at the same time                                  |

Each works on an array of any kind, starts a thread for each processor, and returns when they have ended. A lambda that takes a number first gets the place of its element, or of its part: `weavec::parallel_chunks(pixels, width, [](std::size_t y, std::span<int> row) { … })` goes over the rows of an image. If a lambda throws, you get the exception then. A lambda that would race is an error where you wrote it:

```cpp rejected thread-lent
#include <weavec/parallel.h>

long total(const std::vector<int> &values) {
  long sum = 0;
  weavec::parallel_for_each(values, [&sum](int value) { sum += value; });
  return sum;
}
```

Write `weavec::parallel_reduce(values, 0L, std::identity())`. Starting the threads takes some 30 µs for each, so a loop that is shorter than that is faster without them. The header is plain C++20, and other compilers accept it too.

### Give each thread a part of an array

To let several threads change longer stretches of one array, give each a part of it. `<weavec/parts.h>` cuts an array into parts that share no element:

```cpp accepted
#include <weavec/parts.h>

void scale(std::vector<double> &values, double factor) {
  std::vector<std::jthread> workers;
  for (const std::span<double> part : weavec::chunks(values, 10'000))
    workers.emplace_back([part, factor] {
      for (double &value : part)
        value *= factor;
    });
}

void sort_halves(std::span<int> numbers) {
  const auto [low, high] = weavec::split_at(numbers, numbers.size() / 2);
  std::jthread worker([low] { std::ranges::sort(low); });
  std::ranges::sort(high);
}
```

`weavec::chunk(values, i, size)` is the part at the index `i`, for a loop that counts. `first` and `subspan` of a `std::span` are followed as well, when both parts are cut at the same number. Two iterators into the array say nothing about what lies between them, so a thread that is given those has the whole array.

What a parameter refers to is the caller's, and the caller waits for this function. So it can be lent in the same way, and members of the object too, to a thread that a local of the function holds. A thread that goes on after the function returns, such as one in a member, needs a `std::shared_ptr<const T>`, a copy or a lock.

<!-- since 0.26.0 -->

Version %VERSION% has no `<weavec/parallel.h>`, does not lend parameters or members, nor the elements of a range-based `for`, and does not look into a lambda that a template gives its threads.
<!-- /since -->

## Put the lock and the data in one class

A class with one `std::mutex` can be shared, because the compiler makes sure that its other members are only used under the lock. Values leave it by copy or by move. A reference would outlive the lock, so returning one is an [`escape`](/reference/rules/escape/).

```cpp accepted
class Queue {
public:
  void push(std::string item) {
    {
      const std::lock_guard lock(mu_);
      items_.push_back(std::move(item));
    }
    ready_.notify_one();
  }
  std::optional<std::string> pop() {
    std::unique_lock lock(mu_);
    ready_.wait(lock, [this] { return closed_ || !items_.empty(); });
    if (items_.empty())
      return std::nullopt;
    std::string item = std::move(items_.front());
    items_.erase(items_.begin());
    return item;
  }
  void close() {
    {
      const std::lock_guard lock(mu_);
      closed_ = true;
    }
    ready_.notify_all();
  }
private:
  std::mutex mu_;
  std::condition_variable ready_;
  std::vector<std::string> items_;
  bool closed_ = false;
};

std::size_t consume(const std::vector<std::string> &lines) {
  Queue queue;
  std::size_t total = 0;
  {
    std::jthread worker([&queue, &total] {
      while (std::optional<std::string> line = queue.pop())
        total += line->size();
    });
    for (const std::string &line : lines)
      queue.push(line);  // 'queue' is shareable: not lent
    queue.close();
  }
  return total;
}
```

## A class with its own thread

The thread uses `this`, so the class has to be shareable, and must not be copied or moved. Declare the thread last. It is then joined before the members it uses are destroyed. If the class has virtual functions, make it `final`.

```cpp accepted
class Ticker {
public:
  Ticker() : thread_([this](std::stop_token stop) { run(stop); }) {}
  Ticker(const Ticker &) = delete;
  Ticker &operator=(const Ticker &) = delete;
  int ticks() const { return ticks_.load(); }
private:
  void run(const std::stop_token &stop) {
    while (!stop.stop_requested())
      ++ticks_;
  }
  std::atomic<int> ticks_{0};
  std::jthread thread_;                     // last
};
```

## A pool

A `std::function` does not say what it captured. `WEAVEC_SENDS` on the parameter tells callers that the task will run on another thread, so what they capture has to be sendable:

```cpp accepted
class Pool {
public:
  explicit Pool(int threads) {
    for (int i = 0; i < threads; ++i)
      workers_.emplace_back([this] { run(); });
  }
  Pool(const Pool &) = delete;
  Pool &operator=(const Pool &) = delete;
  ~Pool() {
    {
      const std::lock_guard lock(mu_);
      stop_ = true;
    }
    ready_.notify_all();
  }
  void submit(std::function<void()> WEAVEC_SENDS task) {
    {
      const std::lock_guard lock(mu_);
      tasks_.push_back(std::move(task));
    }
    ready_.notify_one();
  }
private:
  void run() {
    for (;;) {
      std::function<void()> task;
      {
        std::unique_lock lock(mu_);
        ready_.wait(lock, [this] { return stop_ || !tasks_.empty(); });
        if (tasks_.empty())
          return;
        task = std::move(tasks_.front());
        tasks_.pop_front();
      }
      task();
    }
  }
  std::mutex mu_;
  std::condition_variable ready_;
  std::deque<std::function<void()>> tasks_;
  bool stop_ = false;
  std::vector<std::jthread> workers_;
};

void log_all(Pool &pool, std::vector<std::string> lines) {
  auto total = std::make_shared<std::atomic<std::size_t>>(0);
  for (std::string &line : lines)
    pool.submit([total, line = std::move(line)] { *total += line.size(); });
}
```

The compiler asks for `WEAVEC_SENDS` wherever a class with a mutex keeps a callable it was given, also inside a struct, a map or a `std::any`. It goes on a struct that holds one too:

```cpp accepted
struct Job { int id; std::function<void()> run; };

class Jobs {
public:
  void add(Job WEAVEC_SENDS job) {
    const std::lock_guard lock(mu_);
    jobs_[job.id] = std::move(job);
  }
private:
  std::mutex mu_;
  std::map<int, Job> jobs_;
};
```

## Snapshots, and `Locked<T>`

To let many threads read something that changes now and then, share a `std::shared_ptr<const T>` and replace it under a lock. The second class below is Rust's `Mutex<T>` in a few lines: the value can only be reached through `with`, while the lock is held.

```cpp accepted
struct Routes { std::map<std::string, int> backends; };

class Router {
public:
  std::shared_ptr<const Routes> snapshot() const {
    const std::lock_guard lock(mu_);
    return routes_;
  }
  void add(const std::string &prefix, int backend) {
    auto next = std::make_shared<Routes>(*snapshot());
    next->backends[prefix] = backend;
    const std::lock_guard lock(mu_);
    routes_ = std::move(next);             // no other handle can change it
  }
private:
  mutable std::mutex mu_;
  std::shared_ptr<const Routes> routes_ = std::make_shared<const Routes>();
};

template <class T> class Locked {
public:
  explicit Locked(T value) : value_(std::move(value)) {}
  template <class F> auto with(F f) {
    const std::lock_guard lock(mu_);
    return f(value_);
  }
private:
  mutable std::mutex mu_;
  T value_;
};

std::size_t record(Locked<std::vector<std::string>> &log,
                   std::string line) {
  return log.with(
      [line = std::move(line)](std::vector<std::string> &lines) mutable {
        lines.push_back(std::move(line));
        return lines.size();
      });
}
```

## Correct code that the rules reject

The rules know these patterns and no others. They turn down some correct code:

- a mutex next to the data it guards, both locals or globals. Put the two in a class, or for locals in a struct: `struct { std::mutex mutex; std::map<std::string, int> total; } shared;`. The function that has such a local needs the lock only while a thread has it, not after the last `join()`;
- a class with two mutexes. Split it;
- `lock()` and `unlock()` by hand. Use `std::lock_guard`;
- one thread publishing data to another through a flag, with release and acquire. Use a future, or a lock.

Each error's note has the rewrite.

A member function that locks a mutex its caller already holds is rejected, if both are in the same file. Other deadlocks and lock order are outside the rules, and so is code that checks something under a lock and acts on it under a second one. What threads do in guarded code is not checked either.
