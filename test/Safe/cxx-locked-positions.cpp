// RFC 0046, amendment 50: a list and the iterators into it that other members of
// a locked class keep are guarded by the one lock: a cache by order of use. An
// iterator is used under the lock only, and the list keeps its elements.
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
using List = std::list<std::pair<int, std::string>>;
class Recent {
public:
  void add(int key, std::string value) {
    const std::scoped_lock lock(mutex_);
    if (const auto found = where_.find(key); found != where_.end()) {
      found->second->second = std::move(value);
      items_.splice(items_.begin(), items_, found->second);
      return;
    }
    items_.emplace_front(key, std::move(value));
    where_[key] = items_.begin();
    if (items_.size() > 10) {
      where_.erase(items_.back().first);
      items_.pop_back();
    }
  }
  std::optional<std::string> get(int key) {
    const std::scoped_lock lock(mutex_);
    const auto found = where_.find(key);
    if (found == where_.end())
      return std::nullopt;
    items_.splice(items_.begin(), items_, found->second);
    return found->second->second;
  }
  void clear() {
    const std::scoped_lock lock(mutex_);
    where_.clear();
    items_.clear();
  }
  void take(List &more) {
    const std::scoped_lock lock(mutex_);
    items_.splice(items_.begin(), more);
  }
  std::string late(int key) {
    List::iterator at;
    {
      const std::scoped_lock lock(mutex_);
      at = where_[key];
    }
    return at->second; // expected-error {{'at' was taken under the lock 'lock', which was released here [weavec-safe:stale-borrow]}}
  }
  std::string unlocked(int key) {
    std::unique_lock lock(mutex_);
    const auto copy = where_;
    lock.unlock();
    return copy.at(key)->second; // expected-error {{'copy' was taken under the lock 'lock', which was released here [weavec-safe:stale-borrow]}}
  }
  List::iterator given(int key) {
    const std::scoped_lock lock(mutex_);
    return where_[key]; // expected-error {{a reference into 'where_' is returned past the lock that guards it [weavec-safe:escape]}}
  }
  void set(int key, List::iterator at) {
    const std::scoped_lock lock(mutex_);
    where_[key] = at; // expected-error {{'this->where_[key]' would keep an iterator into a list that the lock 'lock' does not guard [weavec-safe:thread-share]}}
  }
  void other(Recent &other) {
    const std::scoped_lock lock(mutex_, other.mutex_);
    where_[1] = other.items_.begin(); // expected-error {{'this->where_[1]' would keep a borrow of the parameter 'other.items_', which is lent for the call only [weavec-safe:escape]}}
  }
  void swapped(List &other) {
    const std::scoped_lock lock(mutex_);
    items_.swap(other); // expected-error {{the elements of 'items_' may go to another list here, and 'Recent' keeps iterators to them [weavec-safe:lock-held]}}
  }
  void spliced(List &other) {
    const std::scoped_lock lock(mutex_);
    other.splice(other.begin(), items_); // expected-error {{the elements of 'items_' may go to another list here, and 'Recent' keeps iterators to them [weavec-safe:lock-held]}}
  }
  List all() {
    const std::scoped_lock lock(mutex_);
    return std::exchange(items_, {}); // expected-error {{the elements of 'items_' may go to another list here, and 'Recent' keeps iterators to them [weavec-safe:lock-held]}}
  }

private:
  std::mutex mutex_;
  List items_;
  std::unordered_map<int, List::iterator> where_;
};
void share(const std::shared_ptr<Recent> &recent) {
  std::jthread one([recent] { recent->add(1, "one"); });
  recent->add(2, "two");
}
struct NoList {
  std::mutex mutex;
  std::map<int, List::iterator> where;
};
void noList(const std::shared_ptr<NoList> &given) {
  std::jthread one([given] {}); // expected-error {{'given' is shared with a thread, and 'std::shared_ptr<NoList>' is not safe to share [weavec-safe:thread-share]}}
}
struct Vector {
  std::mutex mutex;
  std::vector<int> items;
  std::map<int, std::vector<int>::iterator> where;
};
void vector(const std::shared_ptr<Vector> &given) {
  std::jthread one([given] {}); // expected-error {{'given' is shared with a thread, and 'std::shared_ptr<Vector>' is not safe to share [weavec-safe:thread-share]}}
}
struct Also {
  std::mutex mutex;
  List items;
  std::map<int, std::pair<List::iterator, int *>> where;
};
void also(const std::shared_ptr<Also> &given) {
  std::jthread one([given] {}); // expected-error {{'given' is shared with a thread, and 'std::shared_ptr<Also>' is not safe to share [weavec-safe:thread-share]}}
}
struct NoLock {
  List items;
  std::map<int, List::iterator> where;
};
void noLock(const std::shared_ptr<NoLock> &given) {
  std::jthread one([given] {}); // expected-error {{'given' is shared with a thread, and 'std::shared_ptr<NoLock>' is not safe to share [weavec-safe:thread-share]}}
}
// A number that is found beside a position is returned past the lock.
class Names {
public:
  bool add(const std::string &name) {
    const std::scoped_lock lock(mutex_);
    const auto [at, added] = names_.insert(name);
    return added;
  }

private:
  std::mutex mutex_;
  std::set<std::string> names_;
};
