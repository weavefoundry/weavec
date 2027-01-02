// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046, amendment 55: a lock that is reached through a smart pointer or an
// optional guards what is reached by the same path.
#include <weavec.h>

#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

struct Item {
  std::string name;
  std::vector<int> numbers;
};

struct Core {
  std::mutex mutex;
  std::condition_variable ready;
  std::vector<Item> items;
  std::map<std::string, Item> named;
  std::unique_ptr<Item> one;
  std::shared_ptr<Item> shared;
  bool closed = false;
};

struct Child {
  std::mutex mutex;
  std::vector<std::string> names;
};

void use(const Item &item);
static void edit(Item &item) { item.name = "edited"; }

// A class whose state is shared with threads.
class Queue {
  std::shared_ptr<Core> core_ = std::make_shared<Core>();
  std::unique_ptr<Child> own_ = std::make_unique<Child>();
  std::optional<Child> maybe_;
  Child first_;
  Child second_;

  void renew() { own_ = std::make_unique<Child>(); }

public:
  void push(Item item) const {
    {
      const std::lock_guard lock(core_->mutex);
      core_->items.push_back(std::move(item));
    }
    core_->ready.notify_one();
  }
  bool pop(Item &item) const {
    std::unique_lock lock(core_->mutex);
    core_->ready.wait(
        lock, [this] { return core_->closed || !core_->items.empty(); });
    if (core_->items.empty())
      return false;
    item = std::move(core_->items.back());
    core_->items.pop_back();
    return true;
  }
  // By references, iterators and functions.
  void change() {
    const std::lock_guard lock(core_->mutex);
    for (Item &item : core_->items)
      item.name = "x";
    for (auto &[key, item] : core_->named)
      item.numbers.push_back(1);
    if (auto at = core_->named.find("y"); at != core_->named.end())
      at->second.name.clear();
    core_->one->name = "z";
    edit(core_->items.back());
  }
  void members() {
    std::scoped_lock both(first_.mutex, second_.mutex);
    first_.names = second_.names;
    const std::lock_guard lock(own_->mutex);
    own_->names.clear();
  }
  void optional() {
    if (maybe_) {
      const std::lock_guard lock(maybe_->mutex);
      maybe_->names.clear();
    }
  }
  int each(auto run) const {
    const std::lock_guard lock(core_->mutex);
    int all = 0;
    for (Item &item : core_->items)
      all += run(item);
    return all;
  }

  // Another object's lock, or none.
  void other(Queue &queue) {
    const std::lock_guard lock(first_.mutex);
    second_.names.clear(); // expected-error {{'names' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
    queue.first_.names.clear(); // expected-error {{'names' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
    core_->items.clear(); // expected-error {{'items' is used without a lock on 'mutex' [weavec-safe:lock-held]}} // expected-error {{'this->core_->items' is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
  }
  // What the shared object shares again is not guarded.
  void further() {
    const std::lock_guard lock(core_->mutex);
    core_->shared->name = "x"; // expected-error {{'this->core_->shared->name' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
    Item &item = *core_->shared;
    item.name = "y"; // expected-error {{'item.name' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
  }
  // The pointer has another object.
  void assigned() {
    const std::lock_guard lock(own_->mutex);
    own_ = std::make_unique<Child>();
    own_->names.clear(); // expected-error {{'names' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
  } // expected-error {{'lock' points into 'own_', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  void renewed() {
    const std::lock_guard lock(own_->mutex);
    renew();
    own_->names.clear(); // expected-error {{'names' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
  } // expected-error {{'lock' points into 'own_', which 'renew' may have changed [weavec-safe:stale-borrow]}}
  void emptied() {
    const std::lock_guard lock(maybe_->mutex);
    maybe_.reset();
  } // expected-error {{'lock' points into 'maybe_', which 'reset' may have changed [weavec-safe:stale-borrow]}}
  // A borrow past the lock.
  void later() {
    const Item *item = nullptr;
    {
      const std::lock_guard lock(core_->mutex);
      item = &core_->items[0];
    }
    use(*item); // expected-error {{'item' was taken under the lock 'lock', which was released here [weavec-safe:stale-borrow]}}
  }
  void loop() {
    const std::lock_guard lock(core_->mutex);
    for (Item &item : core_->items) // expected-error {{the loop over 'this->core_->items' continues after 'push_back' may have changed 'core_' [weavec-safe:stale-borrow]}}
      core_->items.push_back(item);
  }
};

using Shared = std::shared_ptr<Core>;

void swapped(Shared core, Shared next) {
  const std::lock_guard lock(core->mutex);
  core.swap(next);
  core->items.clear(); // expected-error {{'items' is used without a lock on 'mutex' [weavec-safe:lock-held]}} // expected-error {{'core->items' is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
} // expected-error {{'lock' points into 'core', which 'swap' may have changed [weavec-safe:stale-borrow]}}

void taken(std::unique_ptr<Child> child) {
  const std::lock_guard lock(child->mutex);
  child.reset();
} // expected-error {{'lock' points into 'child', which 'reset' may have changed [weavec-safe:stale-borrow]}}

// Of an owner in what another lock guards, until that is given back.
struct Parent {
  std::mutex mutex;
  std::unique_ptr<Child> child;
};
void within(std::shared_ptr<Parent> parent) {
  std::unique_lock lock(parent->mutex);
  const std::lock_guard inner(parent->child->mutex);
  parent->child->names.clear();
}
void given(std::shared_ptr<Parent> parent) {
  std::unique_lock lock(parent->mutex);
  const std::lock_guard inner(parent->child->mutex);
  lock.unlock();
} // expected-error {{'inner' was taken under the lock 'lock', which was released here [weavec-safe:stale-borrow]}}

// Lambdas: what they capture.
void called(Shared core) {
  const std::lock_guard lock(core->mutex);
  const Item &item = core->items[0];
  auto add = [core] { core->items.push_back({}); };
  auto close = [&] { core->closed = true; };
  close();
  use(item);
  add();
  use(item); // expected-error {{'item' was taken from 'core' before the call of 'add', which changes 'core' [weavec-safe:stale-borrow]}}
}
void older(Shared core, Shared next) {
  auto add = [core] { core->items.push_back({}); }; // expected-error {{'items' is used without a lock on 'mutex' [weavec-safe:lock-held]}} // expected-error {{'core->items' is reached through a 'std::shared_ptr', and 'push_back' may change what it owns [weavec-safe:owner-path]}}
  core = next;
  const std::lock_guard lock(core->mutex);
  add();
}
void replaces(Shared core) {
  auto add = [core]() mutable {
    core = std::make_shared<Core>();
    core->items.push_back({}); // expected-error {{'items' is used without a lock on 'mutex' [weavec-safe:lock-held]}} // expected-error {{'core->items' is reached through a 'std::shared_ptr', and 'push_back' may change what it owns [weavec-safe:owner-path]}}
  };
  const std::lock_guard lock(core->mutex);
  add();
}

// Two names of one object.
struct Again {
  std::recursive_mutex mutex;
  std::vector<std::string> names;
};
std::size_t twice(std::shared_ptr<Again> one) {
  const std::lock_guard lock(one->mutex);
  const std::string &name = one->names[0];
  std::shared_ptr<Again> two = one;
  const std::lock_guard second(two->mutex);
  two->names.push_back("x");
  return name.size(); // expected-error {{'name' is used after a second lock was taken, which may be on the object whose lock 'lock' holds [weavec-safe:stale-borrow]}}
}
