// RFC 0046 amendment 25: a `std::recursive_mutex` guards as a `std::mutex` does,
// but the thread that holds it can lock it again: a call of the program ends the
// borrows of what it guards.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <vector>
class Tree {
public:
  void add(int v) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    values_.push_back(v);
    if (v > 0)
      add(v - 1);
  }
  std::size_t size() const {
    std::scoped_lock lock(mutex_);
    return values_.size();
  }
  void two() {
    std::unique_lock a(mutex_);
    values_.push_back(1);
    {
      std::lock_guard b(mutex_);
      values_.push_back(2);
    }
    values_.push_back(3);
  }

private:
  mutable std::recursive_mutex mutex_;
  std::vector<int> values_;
};
class Bad {
public:
  void add(int v) { values_.push_back(v); } // expected-error {{'values_' is used without a lock on 'mutex_' [weavec-safe:lock-held]}}
  std::size_t size() const {
    std::scoped_lock lock(mutex_);
    return values_.size();
  }

private:
  mutable std::recursive_mutex mutex_;
  std::vector<int> values_;
};
class Timed {
public:
  void add(int v) {
    std::unique_lock lock(mutex_);
    values_.push_back(v);
  }
  std::size_t size() const {
    std::shared_lock lock(mutex_);
    return values_.size();
  }

private:
  mutable std::shared_timed_mutex mutex_;
  std::vector<int> values_;
};
int run() {
  Tree t;
  {
    std::jthread a([&t] { t.add(3); });
    std::jthread b([&t] { t.add(3); });
  }
  return (int)t.size();
}
class Twice {
public:
  void add() {
    std::lock_guard<std::recursive_mutex> a(mutex_);
    const int &first = values_[0];
    {
      std::lock_guard<std::recursive_mutex> b(mutex_);
      values_.push_back(1);
    }
    n_ = first; // expected-error {{'first' points into 'values_', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  }

private:
  std::recursive_mutex mutex_;
  std::vector<int> values_;
  int n_ = 0;
};
class Nested {
public:
  void add() {
    std::lock_guard<std::recursive_mutex> a(mutex_);
    const int &first = values_[0];
    grow();
    n_ = first; // expected-error {{'first' points into 'this object', which 'grow' may have changed [weavec-safe:stale-borrow]}}
  }
  void grow() {
    std::lock_guard<std::recursive_mutex> b(mutex_);
    values_.push_back(1);
  }

private:
  std::recursive_mutex mutex_;
  std::vector<int> values_;
  int n_ = 0;
};
int weigh(int v);
class Weighed {
public:
  int sum() const {
    std::lock_guard<std::recursive_mutex> a(mutex_);
    int n = 0;
    for (const int &v : values_) // expected-error {{the loop over 'this->values_' continues after the call to 'weigh', which may lock again what 'a' locks and change it [weavec-safe:stale-borrow]}}
      n += weigh(v);
    return n;
  }

private:
  mutable std::recursive_mutex mutex_;
  std::vector<int> values_;
};
class Held {
public:
  int sum() const {
    std::lock_guard<std::recursive_mutex> a(mutex_);
    const int &v = values_[0];
    const int w = weigh(1);
    return v + w; // expected-error {{'v' points into what 'a' guards, and the call to 'weigh' may lock it again and change it [weavec-safe:stale-borrow]}}
  }

private:
  mutable std::recursive_mutex mutex_;
  std::vector<int> values_;
};
class Plain {
public:
  int sum() const {
    std::lock_guard<std::mutex> a(mutex_);
    const int &v = values_[0];
    const int w = weigh(1);
    return v + w;
  }

private:
  mutable std::mutex mutex_;
  std::vector<int> values_;
};
class ByIndex {
public:
  int sum() const {
    std::lock_guard<std::recursive_mutex> a(mutex_);
    int n = 0;
    for (std::size_t i = 0; i < values_.size(); ++i)
      n += weigh(values_[i]);
    return n;
  }

private:
  mutable std::recursive_mutex mutex_;
  std::vector<int> values_;
};
class TimedAgain {
public:
  void add(int v) {
    std::unique_lock lock(mutex_);
    values_.push_back(v);
  }

private:
  std::recursive_timed_mutex mutex_;
  std::vector<int> values_;
};
