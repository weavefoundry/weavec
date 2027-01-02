// RFC 0046 amendment 37: a guard that may hold its lock (`std::try_to_lock`, a
// time, `try_lock`) holds it where a test of it says so.
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <vector>

class Q {
public:
  void ok1(int v) {
    std::scoped_lock lock(mu_);
    q_.push_back(v);
  }
  std::optional<int> ok2() {
    std::unique_lock lock(mu_, std::try_to_lock);
    if (!lock.owns_lock())
      return std::nullopt;
    if (q_.empty())
      return std::nullopt;
    int v = q_.back();
    q_.pop_back();
    return v;
  }
  std::optional<int> ok3() {
    std::unique_lock lock(mu_, std::try_to_lock);
    if (!lock)
      return std::nullopt;
    return static_cast<int>(q_.size());
  }
  std::optional<int> ok4() {
    std::unique_lock lock(mu_, std::try_to_lock);
    if (lock)
      return static_cast<int>(q_.size());
    return std::nullopt;
  }
  int ok5() {
    std::unique_lock lock(mu_);
    int n = static_cast<int>(q_.size());
    lock.unlock();
    n = n * 2;
    lock.lock();
    q_.push_back(n);
    return n;
  }
  int ok6() {
    std::unique_lock lock(mu_, std::defer_lock);
    int n = 3;
    lock.lock();
    q_.push_back(n);
    return n;
  }
  bool ok7() {
    std::unique_lock lock(mu_, std::defer_lock);
    if (!lock.try_lock())
      return false;
    q_.push_back(1);
    return true;
  }
  void ok8() {
    std::unique_lock lock(mu_);
    while (!q_.empty()) {
      int v = q_.back();
      q_.pop_back();
      lock.unlock();
      use(v);
      lock.lock();
    }
  }
  void ok9() {
    std::unique_lock lock(mu_);
    ready_.wait(lock, [this] { return !q_.empty(); });
    q_.pop_back();
    lock.unlock();
    ready_.notify_one();
  }
  bool ok10() {
    if (std::unique_lock lock(mu_, std::try_to_lock); lock) {
      q_.push_back(1);
      return true;
    }
    return false;
  }
  bool ok11() {
    std::unique_lock lock(mu_, std::try_to_lock);
    return lock.owns_lock() && !q_.empty();
  }
  void no1() {
    std::unique_lock lock(mu_, std::try_to_lock);
    q_.push_back(1); // expected-error {{'q_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  }
  void no2() {
    std::unique_lock lock(mu_, std::try_to_lock);
    if (!lock)
      q_.push_back(1); // expected-error {{'q_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  }
  void no3() {
    std::unique_lock lock(mu_);
    lock.unlock();
    q_.push_back(1); // expected-error {{'q_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  }
  void no4() {
    std::unique_lock lock(mu_, std::defer_lock);
    q_.push_back(1); // expected-error {{'q_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  }
  void no5() {
    std::unique_lock lock(mu_, std::defer_lock);
    lock.try_lock();
    q_.push_back(1); // expected-error {{'q_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  }
  int no6() {
    std::unique_lock lock(mu_);
    int &r = q_[0];
    lock.unlock();
    lock.lock();
    return r; // expected-error {{'r' was taken under the lock 'lock', which was released here [weavec-safe:stale-borrow]}}
  }

private:
  static void use(int);
  std::mutex mu_;
  std::condition_variable ready_;
  std::vector<int> q_;
};
class Two {
public:
  void ok1(Two &o) {
    if (&o == this)
      return;
    std::scoped_lock lock(mu_, o.mu_);
    v_.swap(o.v_);
  }
  friend void swap(Two &a, Two &b) {
    if (&a == &b)
      return;
    std::scoped_lock lock(a.mu_, b.mu_);
    a.v_.swap(b.v_);
  }

private:
  std::mutex mu_;
  std::vector<int> v_;
};
class Tests {
public:
  bool yes11() {
    std::unique_lock lock(mu_, std::try_to_lock);
    return lock.owns_lock() && !q_.empty();
  }
  bool yes12() {
    std::unique_lock lock(mu_, std::try_to_lock);
    if (lock.owns_lock() && !q_.empty())
      return true;
    return false;
  }
  bool yes13() {
    std::unique_lock lock(mu_, std::try_to_lock);
    return lock && !q_.empty();
  }
  bool yes14() {
    std::unique_lock lock(mu_, std::try_to_lock);
    return !lock || q_.empty();
  }
  bool yes15() {
    std::unique_lock lock(mu_, std::try_to_lock);
    return lock ? q_.empty() : false;
  }
  bool yes16() {
    std::unique_lock lock(mu_, std::try_to_lock);
    bool b = lock.owns_lock() && !q_.empty();
    return b;
  }
  bool yes17(int n) {
    std::unique_lock lock(mu_, std::try_to_lock);
    if (!lock || n > 3)
      return false;
    return q_.empty();
  }
  bool yes18(int n) {
    std::unique_lock lock(mu_, std::defer_lock);
    while (!lock.try_lock())
      --n;
    return q_.empty();
  }
  bool yes19(int n) {
    std::unique_lock lock(mu_, std::defer_lock);
    if (n > 1 && lock.try_lock() && !q_.empty()) {
      q_.clear();
      return true;
    }
    return false;
  }
  bool yes20(int n) {
    std::unique_lock lock(mu_, std::try_to_lock);
    if (!(lock && n > 1))
      return false;
    return q_.empty();
  }
  void yes21(int n) {
    std::unique_lock lock(mu_, std::try_to_lock);
    if (!lock) {
      n++;
      lock.lock();
    }
    q_.push_back(n);
  }
  void yes22(int n) {
    std::unique_lock lock(mu_, std::defer_lock);
    for (int i = 0; i < n; ++i) {
      if (!lock.try_lock())
        continue;
      q_.push_back(i);
      lock.unlock();
    }
  }
  bool no30(int n) {
    std::unique_lock lock(mu_, std::try_to_lock);
    if (lock || n > 3)
      return q_.empty(); // expected-error {{'q_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
    return false;
  }
  bool no31(int n) {
    std::unique_lock lock(mu_, std::try_to_lock);
    if (!lock && n > 3)
      return true;
    return q_.empty(); // expected-error {{'q_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  }
  bool no32() {
    std::unique_lock lock(mu_, std::try_to_lock);
    return lock || q_.empty(); // expected-error {{'q_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  }
  bool no33() {
    std::unique_lock lock(mu_, std::try_to_lock);
    if (lock)
      lock.unlock();
    return q_.empty(); // expected-error {{'q_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  }
  bool no34(int n) {
    std::unique_lock lock(mu_, std::try_to_lock);
    while (lock) {
      lock.unlock();
      if (n)
        break;
    }
    return q_.empty(); // expected-error {{'q_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  }
  bool no35(int n) {
    std::unique_lock lock(mu_, std::try_to_lock);
    if (!(lock && n > 1))
      return q_.empty(); // expected-error {{'q_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
    return false;
  }
  int no36() {
    std::unique_lock lock(mu_, std::try_to_lock);
    if (!lock)
      return 0;
    int &r = q_[0];
    lock.unlock();
    if (lock.try_lock())
      return r; // expected-error {{'r' was taken under the lock 'lock', which was released here [weavec-safe:stale-borrow]}}
    return 0;
  }
  int &no37() {
    std::unique_lock lock(mu_, std::try_to_lock);
    if (!lock)
      std::abort();
    return q_[0]; // expected-error {{a reference into 'q_' is returned past the lock that guards it [weavec-safe:escape]}}
  }
  bool no38() {
    {
      std::unique_lock lock(mu_, std::try_to_lock);
      if (!lock)
        return false;
    }
    return q_.empty(); // expected-error {{'q_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  }
  bool no39() {
    std::unique_lock a(mu_);
    std::unique_lock b(mu_, std::defer_lock);
    a.unlock();
    if (b.try_lock()) {
      b.unlock();
    }
    return q_.empty(); // expected-error {{'q_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  }

private:
  std::mutex mu_;
  std::vector<int> q_;
};
class Timed {
public:
  bool yes1(int k) {
    std::unique_lock lock(mu_, std::chrono::milliseconds(5));
    if (!lock)
      return false;
    v_.push_back(k);
    return true;
  }
  bool yes2(int k) {
    std::unique_lock lock(mu_, std::defer_lock);
    if (lock.try_lock_for(std::chrono::milliseconds(5))) {
      v_.push_back(k);
      return true;
    }
    return false;
  }
  bool yes3(int k) {
    std::unique_lock lock(mu_, std::defer_lock);
    if (!lock.try_lock_until(std::chrono::steady_clock::now() +
                             std::chrono::milliseconds(k)))
      return false;
    v_.push_back(k);
    return true;
  }
  bool yes4() {
    std::shared_lock lock(mu_, std::try_to_lock);
    return lock && v_.empty();
  }
  bool no5(int k) {
    std::shared_lock lock(mu_, std::try_to_lock);
    if (!lock)
      return false;
    v_.push_back(k); // expected-error {{'v_' is changed under a shared lock on 'mu_', which other readers hold too [weavec-safe:lock-held]}}
    return true;
  }
  bool no6(int k) {
    std::unique_lock lock(mu_, std::chrono::milliseconds(5));
    v_.push_back(k); // expected-error {{'v_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
    return true;
  }

private:
  std::shared_timed_mutex mu_;
  std::vector<int> v_;
};
class Pair {
  std::mutex mu_;
  std::vector<int> v_;

public:
  bool yes1(Pair &o) {
    std::unique_lock a(mu_, std::try_to_lock);
    std::unique_lock b(o.mu_, std::try_to_lock);
    if (!a || !b)
      return false;
    v_.push_back(o.v_[0]);
    return true;
  }
  bool no2(Pair &o) {
    std::unique_lock a(mu_, std::try_to_lock);
    std::unique_lock b(o.mu_, std::try_to_lock);
    if (!a && !b)
      return false;
    v_.push_back(1); // expected-error {{'v_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
    return true;
  }
  bool no3(Pair &o) {
    std::unique_lock a(mu_, std::try_to_lock);
    std::unique_lock b(o.mu_, std::try_to_lock);
    if (!b)
      return false;
    v_.push_back(1); // expected-error {{'v_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
    return true;
  }
};
