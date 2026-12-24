// RFC 0046 §8, amendment 21: what a class with a mutex keeps under it in a
// type that hides what it holds (a `std::function`, a struct, a map or a
// `std::any` of one) may be run by another thread, so whatever is stored
// there, however it is wrapped and wherever it is stored from, is made from
// a WEAVEC_SENDS parameter or from a callable whose captures say that it may
// be sent (`thread-send`).
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <any>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
#include <weavec.h>

using Task = std::function<void()>;
struct Entry {
  int id = 0;
  Task run;
};

// The callable goes into a struct, a map, a pair, an element's member.
class Unmarked {
  std::mutex mu_;
  std::vector<Entry> entries_;
  std::map<std::string, Task> named_;
  std::unordered_map<int, std::vector<Task>> lists_;
  Entry one_;
  std::optional<Entry> maybe_;
  std::vector<std::pair<int, Task>> pairs_;

public:
  void aggregate(Task f) {
    const std::lock_guard lock(mu_);
    entries_.push_back(Entry{1, std::move(f)}); // expected-error {{'std::move(f)' is stored in 'this->entries_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  void emplaced(Task f) {
    const std::lock_guard lock(mu_);
    entries_.emplace_back(1, std::move(f)); // expected-error {{'std::move(f)' is stored in 'this->entries_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  void local(Task f) {
    Entry entry{.id = 1, .run = std::move(f)};
    const std::lock_guard lock(mu_);
    entries_.push_back(std::move(entry)); // expected-error {{'std::move(entry)' is stored in 'this->entries_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  void assignedLocal(Task f) {
    Entry entry;
    entry.run = std::move(f);
    const std::lock_guard lock(mu_);
    entries_.push_back(entry); // expected-error {{'entry' is stored in 'this->entries_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  void subscript(const std::string &name, Task f) {
    const std::lock_guard lock(mu_);
    named_[name] = std::move(f); // expected-error {{'std::move(f)' is stored in 'this->named_[name]', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  void element(int id, Task f) {
    const std::lock_guard lock(mu_);
    lists_[id].push_back(std::move(f)); // expected-error {{'std::move(f)' is stored in 'this->lists_[id]', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  void insert(const std::string &name, Task f) {
    const std::lock_guard lock(mu_);
    named_.insert_or_assign(name, f); // expected-error {{'f' is stored in 'this->named_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
    named_.emplace(name, f); // expected-error {{'f' is stored in 'this->named_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
    named_.insert({name, f}); // expected-error {{'f' is stored in 'this->named_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  void member(Task f) {
    const std::lock_guard lock(mu_);
    one_.run = std::move(f); // expected-error {{'std::move(f)' is stored in 'this->one_.run', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  void reference(Task f) {
    const std::lock_guard lock(mu_);
    Entry &entry = entries_.front();
    entry.run = std::move(f); // expected-error {{'std::move(f)' is stored in 'entry.run', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  void iterator(const std::string &name, Task f) {
    const std::lock_guard lock(mu_);
    if (auto it = named_.find(name); it != named_.end())
      it->second = std::move(f); // expected-error {{'std::move(f)' is stored in 'it->second', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  void range(Task f) {
    const std::lock_guard lock(mu_);
    for (Entry &entry : entries_)
      entry.run = f; // expected-error {{'f' is stored in 'entry.run', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  void swapped(std::vector<Entry> entries) {
    const std::lock_guard lock(mu_);
    std::swap(entries_, entries); // expected-error {{'entries' is stored in 'this->entries_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  void optional(Entry e) {
    const std::lock_guard lock(mu_);
    maybe_ = std::move(e); // expected-error {{'std::move(e)' is stored in 'this->maybe_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  void pair(Task f) {
    const std::lock_guard lock(mu_);
    pairs_.push_back(std::make_pair(1, std::move(f))); // expected-error {{'std::move(f)' is stored in 'this->pairs_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  static void put(std::vector<Entry> &into, Task f) {
    into.push_back({2, std::move(f)});
  }
  void helper(Task f) {
    const std::lock_guard lock(mu_);
    put(entries_, std::move(f)); // expected-error {{'std::move(f)' is stored in 'this->entries_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  template <class F> void visit(F f) {
    const std::lock_guard lock(mu_);
    f(entries_); // expected-error {{'f' is called with 'this->entries_', where it may store a callable that another thread runs, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  void visits(Task f) {
    visit([f](std::vector<Entry> &e) { e.push_back({1, f}); });
  }
  void inLambda(Task f) {
    const std::lock_guard lock(mu_);
    std::for_each(entries_.begin(), entries_.end(), [&](Entry &e) { e.run = f; }); // expected-error {{'f' is stored in 'e.run', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
};

// A constructor stores in its members too.
class Constructed {
  std::mutex mu_;
  Task task_;
  Entry entry_;

public:
  explicit Constructed(Task f) : task_(f), entry_{1, std::move(f)} {} // expected-error {{'f' is stored in 'task_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}} expected-error {{'std::move(f)' is stored in 'entry_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  void run() {
    const std::lock_guard lock(mu_);
    task_();
  }
};

// `std::any` hides any value, and one two threads can change is not sent.
class Values {
  std::mutex mu_;
  std::map<std::string, std::any> values_;

public:
  void set(const std::string &name, int n) {
    const std::lock_guard lock(mu_);
    values_[name] = n;
    values_["text"] = std::string("abc");
  }
  void share(const std::string &name, std::shared_ptr<int> p) {
    const std::lock_guard lock(mu_);
    values_[name] = p; // expected-error {{'p' is stored in 'this->values_[name]', which another thread may use, and 'int' can be changed by two threads at once [weavec-safe:thread-send]}}
  }
  void unknown(const std::string &name, std::any value) {
    const std::lock_guard lock(mu_);
    values_[name] = std::move(value); // expected-error {{'std::move(value)' is stored in 'this->values_[name]', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
};

// A lambda written there says what it captured.
class Lambdas {
  std::mutex mu_;
  std::vector<Entry> entries_;
  std::map<int, Task> tasks_;

public:
  void add(int id, std::string text, std::shared_ptr<int> shared, int &count) {
    const std::lock_guard lock(mu_);
    entries_.push_back({id, [text] { (void)text.size(); }});
    tasks_[id] = [id] { (void)id; };
    tasks_[id] = [shared] { ++*shared; }; // expected-error {{'shared' is copied into a thread, and 'int' can be changed by two threads at once [weavec-safe:thread-send]}}
    entries_.push_back({id, [&count] { ++count; }}); // expected-error {{the lambda is kept by 'run' and captures 'count' by reference [weavec-safe:escape]}} expected-error {{'count' is captured by reference by a callable stored in 'this->entries_', which may run it on another thread after this function returns [weavec-safe:thread-send]}}
  }
};

// What says that it may be sent, and what a lock already guards.
class Bus {
public:
  int subscribe(Task WEAVEC_SENDS task) {
    const std::lock_guard lock(mu_);
    entries_.push_back(Entry{next_, std::move(task)});
    return next_++;
  }
  void add(Entry WEAVEC_SENDS entry) {
    const std::lock_guard lock(mu_);
    entries_.push_back(std::move(entry));
  }
  void replace(int id, Task WEAVEC_SENDS task) {
    const std::lock_guard lock(mu_);
    auto it = std::ranges::find(entries_, id, &Entry::id);
    if (it != entries_.end())
      it->run = std::move(task);
  }
  void later(int id, Task WEAVEC_SENDS task) {
    Entry entry;
    entry.id = id;
    entry.run = std::move(task);
    std::vector<Entry> batch;
    batch.push_back(std::move(entry));
    batch.push_back(Entry{id, [id] { (void)id; }});
    const std::lock_guard lock(mu_);
    for (Entry &each : batch)
      entries_.push_back(std::move(each));
    names_["a"] = {id, [] {}};
  }
  void remove(int id) {
    const std::lock_guard lock(mu_);
    std::erase_if(entries_, [id](const Entry &e) { return e.id == id; });
    std::erase_if(entries_, [&](const auto &e) { return e.id == id; });
    std::ranges::sort(entries_, [](const Entry &a, const Entry &b) { return a.id < b.id; });
  }
  void fire() {
    std::vector<Entry> copy;
    {
      const std::lock_guard lock(mu_);
      copy = entries_;
    }
    for (const Entry &entry : copy)
      entry.run();
  }
  void drain() {
    std::vector<Entry> ready;
    {
      const std::lock_guard lock(mu_);
      ready.swap(entries_);
      std::swap(names_, spare_);
    }
    for (Entry &entry : ready)
      entry.run();
    const std::lock_guard lock(mu_);
    for (Entry &entry : ready)
      if (entry.id > 3)
        entries_.push_back(std::move(entry));
  }
  template <class F> void submit(F f) {
    const std::lock_guard lock(mu_);
    entries_.push_back({0, std::move(f)}); // expected-error {{'std::move(f)' is stored in 'this->entries_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}
  }
  Task last() {
    const std::lock_guard lock(mu_);
    return entries_.empty() ? Task{} : entries_.back().run;
  }

private:
  std::mutex mu_;
  int next_ = 1;
  std::vector<Entry> entries_;
  std::map<std::string, Entry> names_, spare_;
};
void uses(Bus &bus, std::string name, std::shared_ptr<int> shared, Task task) {
  int hits = 0;
  bus.subscribe([name] { (void)name.size(); });
  bus.subscribe([&hits] { ++hits; }); // expected-error {{'hits' is captured by reference by a callable handed to a WEAVEC_SENDS parameter, which may run it on another thread after this function returns [weavec-safe:thread-send]}} expected-error {{a borrow of 'hits' is stored in what 'subscribe' keeps, which outlives it [weavec-safe:escape]}}
  bus.add({1, [name] { (void)name.size(); }});
  bus.add({1, [shared] { ++*shared; }}); // expected-error {{'shared' is copied into a thread, and 'int' can be changed by two threads at once [weavec-safe:thread-send]}}
  bus.add({1, task}); // expected-error {{'task' is handed to a WEAVEC_SENDS parameter, and what it captured is not in its type [weavec-safe:thread-send]}}
  bus.submit([name] { (void)name.size(); });
}
void submits(Bus &bus, std::shared_ptr<int> shared) {
  bus.submit([shared] { ++*shared; });
}
// A parameter or a local that is assigned another callable is not sent.
void reassigned(Bus &bus, Task other, bool flag, Task WEAVEC_SENDS task) {
  Task local = [] {};
  bus.subscribe(local);
  if (flag)
    local = other;
  bus.subscribe(local); // expected-error {{'local' is handed to a WEAVEC_SENDS parameter, and what it captured is not in its type [weavec-safe:thread-send]}}
  task = std::move(other);
  bus.subscribe(std::move(task)); // expected-error {{'std::move(task)' is handed to a WEAVEC_SENDS parameter, and what it captured is not in its type [weavec-safe:thread-send]}}
}

// With no lock, nothing is another thread's.
class Alone {
  std::vector<Entry> entries_;
  std::any any_;

public:
  void add(Task f, std::shared_ptr<int> p) {
    entries_.push_back({1, std::move(f)});
    any_ = p;
  }
};
