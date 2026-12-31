// RUN: %weavec_cxx %cxx_threads -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046 amendment 70: a lambda that this function calls, or gives to a
// function of the library that calls it, uses a local with a lock without it
// while no thread has the local.
#include <algorithm>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <vector>
struct Shared { std::mutex mutex; std::map<int, int> results; int n = 0; };
void b1() { // guard kept in a function
  Shared s;
  std::jthread t([&s] { std::lock_guard l(s.mutex); s.n++; });
  std::function<int()> f;
  { std::lock_guard l(s.mutex); f = [&s] { return s.n; }; }
  f(); // expected-error {{'f' was taken under the lock 'l', which was released here [weavec-safe:stale-borrow]}}
}
void b2() {
  Shared s;
  std::jthread t([&s] { std::lock_guard l(s.mutex); s.n++; });
  std::function<int()> f;
  { std::lock_guard l(s.mutex); f = std::function<int()>([&s] { return s.n; }); }
  f(); // expected-error {{'f' was taken under the lock 'l', which was released here [weavec-safe:stale-borrow]}}
}
void b3() {
  Shared s;
  auto f = std::bind_front([&s](int k) { return s.n + k; }, 1); // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
  std::jthread t([&s] { std::lock_guard l(s.mutex); s.n++; });
  f();
}
void b4() {
  Shared s;
  auto f = [&s](int k) { return s.n + k; }; // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
  f(1);
  std::jthread t([&s] { std::lock_guard l(s.mutex); s.n++; });
  f(2);
}
void b5(std::vector<int> v) {
  Shared s;
  std::jthread t([&s] { std::lock_guard l(s.mutex); s.n++; });
  std::erase_if(v, [&](int k) { return s.n == k; }); // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
}
void b6(std::vector<int> v) {
  Shared s;
  auto f = [&] { // calls
    std::erase_if(v, [&](int k) { return s.n == k; }); // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
  };
  std::jthread t([&s] { std::lock_guard l(s.mutex); s.n++; });
  f();
}
void a1(std::vector<int> v) {
  Shared s;
  auto f = [&] {
    std::erase_if(v, [&](int k) { return s.n == k; });
  };
  f();
  std::jthread t([&s] { std::lock_guard l(s.mutex); s.n++; });
}
void a2(std::vector<int> v) {
  Shared s;
  { std::jthread t([&s] { std::lock_guard l(s.mutex); s.n++; }); }
  std::ranges::for_each(v, [&s](int k) { s.results[k] = k; });
  std::ranges::sort(v, {}, [&](int k) { return s.results[k]; });
}
void a3() {
  Shared s;
  const auto put = [&s](int k) { s.results[k] = k; };
  put(1);
  std::vector<int> v{1, 2};
  std::ranges::for_each(v, put);
  std::jthread t([&s] { std::lock_guard l(s.mutex); s.n++; });
}
void b7() {
  Shared s;
  const auto put = [&s](int k) { s.results[k] = k; }; // expected-error {{'results' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
  std::jthread t([&s] { std::lock_guard l(s.mutex); s.n++; });
  std::jthread u(put, 2);
}
void b8() {
  Shared s;
  std::vector<std::jthread> ts;
  for (int i = 0; i < 2; ++i) {
    std::vector<int> v{1};
    std::ranges::for_each(v, [&s](int k) { s.results[k] = k; }); // expected-error {{'results' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
    ts.emplace_back([&s] { std::lock_guard l(s.mutex); s.n++; });
  }
}
template <class F> void pf(F &&body) { std::jthread a([&body] { body(1); }); std::jthread b([&body] { body(2); }); }
long b9() { Shared s; pf([&](int i) { s.n += i; }); return s.n; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
long c1() { Shared s; const auto f = [&](int i) { s.n += i; }; pf(f); return s.n; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
long c2() { Shared s; const auto f = [&](int i) { s.n += i; }; f(1); pf(f); return s.n; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
