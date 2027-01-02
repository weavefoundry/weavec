// RFC 0046, amendment 74: a helper that is given a guard may release the
// lock for a while: it holds it again wherever it returns, and is given
// nothing that the lock guards beside it.
//
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <condition_variable>
#include <mutex>
#include <string>
#include <vector>
void io();
class Db {
  std::mutex mu_;
  std::condition_variable cv_;
  std::vector<std::string> items_;
  int n_ = 0;
  void waits(std::unique_lock<std::mutex> &lock, const std::string &item) {
    cv_.wait(lock);
    n_ += item.size();
  }
  void releases(std::unique_lock<std::mutex> &lock) {
    ++n_;
    lock.unlock();
    io();
    lock.lock();
    ++n_;
  }
  void not_again(std::unique_lock<std::mutex> &lock) {
    ++n_;
    lock.unlock();
    io();
  // expected-error@+1 {{a helper returns while 'lock', the guard it was given, may hold no lock [weavec-safe:lock-held]}}
  }
  void sometimes(std::unique_lock<std::mutex> &lock) {
    ++n_;
    lock.unlock();
    // expected-error@+1 {{'n_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
    if (n_ > 1)
      // expected-error@+1 {{a helper returns while 'lock', the guard it was given, may hold no lock [weavec-safe:lock-held]}}
      return;
    lock.lock();
  }

public:
  void a() {
    std::unique_lock lock(mu_);
    if (items_.empty())
      return;
    // expected-error@+1 {{'this->items_.front()' points into what 'lock' guards, and 'waits' may release the lock [weavec-safe:call-alias]}}
    waits(lock, items_.front());
  }
  void b() {
    std::unique_lock lock(mu_);
    std::string &s = items_.front();
    releases(lock);
    // expected-error@+1 {{'s' was taken under the lock 'lock', which was released here [weavec-safe:stale-borrow]}}
    s.clear();
  }
  void c() {
    std::unique_lock lock(mu_);
    releases(lock);
    ++n_;
    lock.unlock();
    io();
    lock.lock();
    ++n_;
  }
};
class Db2 {
  mutable std::mutex mu_;
  std::condition_variable cv_;
  std::vector<std::string> items_;
  std::string one_;
  int n_ = 0;
  void hidden(std::unique_lock<std::mutex> &lock, const std::string &item);
  void hiddenc(const std::unique_lock<std::mutex> &lock,
               const std::string &item);
  void reads(std::unique_lock<std::mutex> &lock, const std::string &item) {
    if (lock.owns_lock())
      n_ += item.size();
  }
  void copies(std::unique_lock<std::mutex> &lock, std::string item) {
    cv_.wait(lock);
    n_ += item.size();
  }
  void deep(std::unique_lock<std::mutex> &lock, const std::string &item) {
    copies(lock, item);
    n_ += item.size();
  }
  void io1(std::unique_lock<std::mutex> &lock) {
    while (n_ < 10) {
      lock.unlock();
      io();
      lock.lock();
      n_++;
    }
  }
  void io2(std::unique_lock<std::mutex> &lock) {
    std::string &s = items_.front();
    io1(lock);
    // expected-error@+1 {{'s' was taken under the lock 'lock', which was released here [weavec-safe:stale-borrow]}}
    s.clear();
  }
  void io3(std::unique_lock<std::mutex> &lock) {
    lock.unlock();
    try {
      io();
    } catch (...) {
      lock.lock();
      n_ = -1;
      return;
    }
    lock.lock();
  }
  void io4(std::unique_lock<std::mutex> &lock) {
    lock.unlock();
    try {
      io();
    } catch (...) {
      // expected-error@+1 {{'n_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
      n_ = -1;
    }
    lock.lock();
  }
  int io5(std::unique_lock<std::mutex> &lock) {
    lock.unlock();
    // expected-error@+1 {{'n_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
    if (n_)
      // expected-error@+1 {{a helper returns while 'lock', the guard it was given, may hold no lock [weavec-safe:lock-held]}}
      return 1;
    lock.lock();
    return 0;
  }
  void io6(std::unique_lock<std::mutex> &lock) {
    lock.unlock();
    throw 1;
  }
  void io7(std::unique_lock<std::mutex> &lock) {
    lock.unlock();
    io();
    if (!lock.owns_lock())
      lock.lock();
    ++n_;
  }

public:
  void a1() {
    std::unique_lock lock(mu_);
    // expected-error@+2 {{'this->items_[0]' points into what 'lock' guards, and 'hidden' may release the lock [weavec-safe:call-alias]}}
    // expected-error@+1 {{'this->items_[0]' points into 'this object', which 'hidden' may change through 'this' [weavec-safe:call-alias]}}
    hidden(lock, items_[0]);
  }
  void a2() {
    std::unique_lock lock(mu_);
    // expected-error@+1 {{'this->items_[0]' points into 'this object', which 'hiddenc' may change through 'this' [weavec-safe:call-alias]}}
    hiddenc(lock, items_[0]);
  }
  void a3() {
    std::unique_lock lock(mu_);
    reads(lock, items_[0]);
  }
  void a4() {
    std::unique_lock lock(mu_);
    copies(lock, items_[0]);
  }
  void a5() {
    std::unique_lock lock(mu_);
    // expected-error@+1 {{'this->items_[0]' points into what 'lock' guards, and 'deep' may release the lock [weavec-safe:call-alias]}}
    deep(lock, items_[0]);
  }
  void a6(const std::string &s) {
    std::unique_lock lock(mu_);
    deep(lock, s);
    hidden(lock, s);
  }
  void a7() {
    std::unique_lock lock(mu_);
    const std::string &s = one_;
    // expected-error@+1 {{'s' points into what 'lock' guards, and 'deep' may release the lock [weavec-safe:call-alias]}}
    deep(lock, s);
  }
  void a8() {
    std::unique_lock lock(mu_);
    try {
      io1(lock);
      ++n_;
    } catch (...) {
      // expected-error@+1 {{'n_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
      ++n_;
    }
  }
  void a9() {
    std::unique_lock lock(mu_);
    try {
      io1(lock);
      ++n_;
    } catch (...) {
      if (!lock.owns_lock())
        lock.lock();
      ++n_;
    }
  }
  void a10() {
    std::unique_lock lock(mu_);
    try {
      reads(lock, "a");
      ++n_;
    } catch (...) {
      ++n_;
    }
  }
};
void freed(std::unique_lock<std::mutex> &lock) {
  // expected-error@+1 {{a helper releases the guard it was given [weavec-safe:lock-held]}}
  lock.unlock();
  io();
  // expected-error@+1 {{'lock' on a guard is not followed by the rules [weavec-safe:not-modeled]}}
  lock.lock();
}
