// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 247: a copy of a lambda that another lambda captured
// holds what it captured, whether the library takes it by value (libc++'s
// `std::function`) or by a reference (libstdc++'s).
#include <functional>
#include <tuple>
#include <memory>
#include <utility>
#include <vector>
#include <weavec.h>
using Fn = std::function<void()>;
struct Task { Fn f; Task(Fn g) : f(std::move(g)) {} };
struct Queue { std::vector<Task> q; std::vector<Fn> f; };
class C {
  int n_ = 0; Queue q_;
  void a() { auto keep = [this] { ++n_; }; auto f = [&](Queue &q) { q.f.push_back(keep); }; f(q_); } // expected-error {{'keep' is kept by 'q.f' and captures 'this' [weavec-safe:escape]}}
  void b() { auto keep = [this] { ++n_; }; auto f = [&](Queue &q) { q.f.push_back(Fn(keep)); }; f(q_); } // expected-error {{'Fn(keep)' is kept by 'q.f' and captures 'this' [weavec-safe:escape]}}
  void c() { auto keep = [this] { ++n_; }; auto f = [&](Queue &q) { q.q.push_back(Task(keep)); }; f(q_); } // expected-error {{'q.q' would keep a callable that holds a borrow of 'keep' [weavec-safe:escape]}}
  void d() { auto keep = [this] { ++n_; }; auto f = [&](Queue &q) { Fn g(keep); q.q.push_back(Task(g)); }; f(q_); } // expected-error {{'q.q' would keep a callable that holds a borrow of 'keep' [weavec-safe:escape]}}
  void e() { auto keep = [this] { ++n_; }; auto f = [&](Queue &q) { auto g = keep; q.f.push_back(g); }; f(q_); } // expected-error {{'g' is kept by 'q.f' and captures 'this' [weavec-safe:escape]}}
  void g(Queue &q) { auto keep = [this] { ++n_; }; q.q.push_back(Task(keep)); } // expected-error {{a callable that captures 'this' is stored in 'q.q' [weavec-safe:escape]}}
  void h(Queue &q) { auto keep = [this] { ++n_; }; q.f.push_back(keep); } // expected-error {{'keep' is kept by 'q.f' and captures 'this' [weavec-safe:escape]}}
  void i(Queue &q) { auto keep = [this] { ++n_; }; Fn g(keep); q.f.push_back(g); } // expected-error {{'g' is kept by 'q.f' and captures 'this' [weavec-safe:escape]}}
  void j(Queue &q) { auto keep = [this] { ++n_; }; auto g = keep; q.f.push_back(g); } // expected-error {{'g' is kept by 'q.f' and captures 'this' [weavec-safe:escape]}}
};
void k(Queue &q) { int n = 0; auto keep = [&n] { ++n; }; auto f = [&](Queue &p) { p.f.push_back(keep); }; f(q); } // expected-error {{'keep' is kept by 'p.f' and captures 'n' by reference [weavec-safe:escape]}}
void l(Queue &q) { int n = 0; auto keep = [&n] { ++n; }; auto f = [&](Queue &p) { p.q.push_back(Task(keep)); }; f(q); } // expected-error {{'p.q' would keep a callable that holds a borrow of 'keep' [weavec-safe:escape]}}
void m(Queue &q) { int n = 0; auto keep = [&n] { ++n; }; auto f = [keep](Queue &p) { p.q.push_back(Task(keep)); }; f(q); } // expected-error {{'p.q' would keep a callable that holds a borrow of 'keep' [weavec-safe:escape]}}
void o(Queue &q) { int n = 0; auto keep = [&n] { ++n; }; q.q.push_back(Task(keep)); } // expected-error {{a borrow of 'n' is stored in 'q.q', which outlives it [weavec-safe:escape]}}
void p(Queue &q) { auto keep = [] {}; auto f = [&](Queue &p) { p.q.push_back(Task(keep)); }; f(q); }
void r(Queue &q) { int n = 0; auto keep = [n] { (void)n; }; auto f = [&](Queue &p) { p.q.push_back(Task(keep)); }; f(q); }
void s(Queue &q) { int n = 0; auto keep = [n] { (void)n; }; auto f = [keep](Queue &p) { p.f.push_back(keep); }; f(q); }
void t(Queue &q) { auto keep = [] {}; auto f = [&](Queue &p) { p.f.push_back(Fn(keep)); }; f(q); }
