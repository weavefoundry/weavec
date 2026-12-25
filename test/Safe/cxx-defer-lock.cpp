// RFC 0046 amendment 33: a guard made with std::defer_lock holds nothing until
// lock(), or a std::lock it is given to.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <mutex>
#include <shared_mutex>
#include <vector>
class A {
  std::mutex m;
  std::vector<int> v;

public:
  int ok(bool now) {
    std::unique_lock lock(m, std::defer_lock);
    if (now) {
      lock.lock();
      return v.empty() ? 0 : v[0];
    }
    return 0;
  }
  int bad() {
    std::unique_lock lock(m, std::defer_lock);
    return v[0]; // expected-error {{'v' is used without a lock on 'm' [weavec-safe:lock-held]}}
  }
  void both(A &o) {
    std::unique_lock a(m, std::defer_lock);
    std::unique_lock b(o.m, std::defer_lock);
    std::lock(a, b);
    v.push_back(o.v[0]);
  }
  void bad2(A &o) {
    std::unique_lock a(m, std::defer_lock);
    std::unique_lock b(o.m, std::defer_lock);
    a.lock();
    v.push_back(o.v[0]); // expected-error {{'v' is used without a lock on 'm' [weavec-safe:lock-held]}}
  }
  void twice() {
    std::unique_lock a(m);
    std::unique_lock b(m, std::defer_lock);
    v.push_back(1);
    b.lock(); // expected-error {{a second lock on 'm', which 'a' already holds here, waits forever [weavec-safe:lock-held]}}
  }
  void bad3() {
    std::unique_lock a(m, std::try_to_lock); // expected-error {{a guard constructed with a tag or from another guard is not followed by the rules [weavec-safe:not-modeled]}}
    v.push_back(1);
  }
};
void local() {
  std::mutex m;
  std::unique_lock l(m, std::defer_lock);
  l.lock();
  l.unlock();
  l.lock();
}
