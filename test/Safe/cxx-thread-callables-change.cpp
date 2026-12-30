// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046 amendment 62: what a lambda that several threads call may not do.
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>
#include <weavec.h>
using V = std::vector<std::string>;
template <class F> void pf(std::size_t n, const F &body) {
  std::vector<std::jthread> team;
  for (std::size_t i = 0; i < n; ++i) team.emplace_back([&body, i] { body(i); });
}
struct M { mutable int hits = 0; int get() const { return ++hits; } };
struct P { int *p; };
void a1(int *p) { pf(3, [p](std::size_t) { *p += 1; }); } // expected-error {{the lambda may change 'p' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void a2(int *p) { pf(3, [&p](std::size_t) { *p += 1; }); } // expected-error {{the lambda may change 'p' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void a3(int &r) { pf(3, [&r](std::size_t) { r += 1; }); } // expected-error {{the lambda may change 'r' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void a4() { int n = 0; pf(3, [&n](std::size_t) { auto g = [&] { ++n; }; g(); }); } // expected-error {{the lambda may change 'n' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void a5() { M m; pf(3, [&m](std::size_t) { (void)m.get(); }); } // expected-error {{the lambda may change 'm' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void a6() { auto p = std::make_shared<int>(1); pf(3, [p](std::size_t) { *p += 1; }); } // expected-error {{the lambda may change 'p' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void a7() { auto p = std::make_shared<int>(1); pf(3, [&p](std::size_t) { *p += 1; }); } // expected-error {{the lambda may change 'p' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void a8() { auto p = std::make_unique<int>(1); pf(3, [&p](std::size_t) { *p += 1; }); } // expected-error {{the lambda may change 'p' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void a9(std::span<int> s) { pf(3, [s](std::size_t i) { s[i] += 1; }); } // expected-error {{the lambda may change 's' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void b1(std::span<const int> s) { pf(3, [s](std::size_t i) { (void)(s[i] + 1); }); }
void b2() { int n = 0; P q{&n}; pf(3, [q](std::size_t) { *q.p += 1; }); } // expected-error {{the lambda may change 'q' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void b3() { int n = 0; std::function<void()> f = [&n] { ++n; }; pf(3, [&f](std::size_t) { f(); }); } // expected-error {{the lambda may change 'f' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void b4() { V v; const V &w = v; pf(3, [&w](std::size_t i) { (void)w[i].size(); }); }
void b5() { V v; pf(3, [&v](std::size_t i) { V &w = v; w[0] = "a"; }); } // expected-error {{the lambda may change 'v' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void b6() { V v; pf(3, [&v](std::size_t i) { for (auto &s : v) s += "a"; }); } // expected-error {{the lambda may change 'v' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void b7() { V v; pf(3, [&v](std::size_t i) { for (const auto &s : v) (void)s.size(); }); }
static void put(V &v) { v.push_back("a"); }
void b8() { V v; pf(3, [&v](std::size_t i) { put(v); }); } // expected-error {{the lambda may change 'v' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void b9() { V v; pf(3, [&v](std::size_t i) { static int k = 0; ++k; }); } // expected-error {{every thread can reach the global 'k', and 'int' is not safe to share [weavec-safe:thread-share]}}
void c1() { int n = 0; pf(3, [&n](std::size_t) { int *p = &n; *p = 1; }); } // expected-error {{the lambda may change 'n' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void c2() { int a[3] = {}; pf(3, [&a](std::size_t i) { a[i] = 1; }); } // expected-error {{the lambda may change 'a' while other threads of 'pf' run [weavec-safe:thread-lent]}}
void c3() { int a[3] = {}; pf(3, [&a](std::size_t i) { (void)(a[i] + 1); }); }
struct Q { std::vector<int> v; int s = 0; std::unique_ptr<int> p; int *raw = nullptr;
  void d1() { pf(3, [this](std::size_t i) { v[i] = 1; }); } // expected-error {{the lambda may change the object while other threads of 'pf' run [weavec-safe:thread-lent]}}
  void d2() { pf(3, [this](std::size_t i) { (void)(v[i] + s); }); }
  void d3() { pf(3, [this](std::size_t i) { *p = 1; }); } // expected-error {{the lambda may change the object while other threads of 'pf' run [weavec-safe:thread-lent]}}
  void d4() { pf(3, [this](std::size_t i) { *raw = 1; }); } // expected-error {{the lambda may change the object while other threads of 'pf' run [weavec-safe:thread-lent]}}
  void d5() { pf(3, [this](std::size_t i) { set(); }); } // expected-error {{the lambda may change the object while other threads of 'pf' run [weavec-safe:thread-lent]}}
  void d6() { pf(3, [this](std::size_t i) { (void)get(); }); }
  void d7() { pf(3, [this](std::size_t i) { (void)look(); }); } // expected-error {{the lambda may change the object while other threads of 'pf' run [weavec-safe:thread-lent]}}
  void d8() { pf(3, [self = this](std::size_t i) { self->s = 1; }); } // expected-error {{the lambda may change 'self' while other threads of 'pf' run [weavec-safe:thread-lent]}}
  void d9() { pf(3, [&me = *this](std::size_t i) { me.s = 1; }); } // expected-error {{the lambda may change 'me' while other threads of 'pf' run [weavec-safe:thread-lent]}}
  void set() { s = 1; } int get() const { return s; } void look() const { *raw = 2; }
};
