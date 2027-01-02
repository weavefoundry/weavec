// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 §2: a coroutine that is kept in a member of the object it uses, and
// who may run it.
#include <weavec/generator.h>
#include <weavec/task.h>
#include <map>
#include <mutex>
#include <functional>
#include <span>
#include <string>
#include <string_view>
using weavec::generator;
using weavec::run;
using weavec::task;
struct S1 { S1(const S1 &) = delete; S1 &operator=(const S1 &) = delete; S1(); std::vector<int> v; std::vector<task<void>> ts;
  task<void> grow() { v.push_back(1); co_return; }
  void add() { ts.push_back(grow()); }
  int bad() { int &x = v[0]; run(std::move(ts[0])); return x; } // expected-error {{'x' was taken from 'this object' before the call to 'run', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
  int bad2() { auto t = grow(); int &x = v[0]; run(std::move(t)); return x; } // expected-error {{'x' points into 'this object', which the destructor of 'task' may change [weavec-safe:stale-borrow]}}
  int bad3() { int &x = v[0]; ts.clear(); return x; }
};
struct S2 { std::vector<int> v; std::vector<task<void>> ts;
  task<void> grow() { v.push_back(1); co_return; }
  void add() { ts.push_back(grow()); } // expected-error {{'this->ts' would hold a reference to the object it is a part of [weavec-safe:escape]}}
  void add2() { ts.emplace_back(grow()); } // expected-error {{'this->ts' would hold a reference to the object it is a part of [weavec-safe:escape]}}
  void add3(S2 &o) { ts.push_back(o.grow()); } // expected-error {{a coroutine that uses the parameter 'o' is stored in 'this->ts', and may go on after the call [weavec-safe:escape]}}
};
task<void> grows(std::vector<int> &v) { v.push_back(1); co_return; }
struct Sched { std::vector<task<void>> ts; void add(task<void> WEAVEC_ESCAPES t) { ts.push_back(std::move(t)); } void go() { for (auto &t : ts) run(std::move(t)); ts.clear(); } };
int c1() { std::vector<int> v{1}; Sched s; s.add(grows(v)); int &x = v[0]; s.go(); return x; } // expected-error {{'x' points into 'v', which the call to 'go' may reach through its object [weavec-safe:stale-borrow]}}
int c2() { std::vector<int> v{1}; Sched s; s.add(grows(v)); s.go(); return v[0]; }
int c3(Sched &s) { std::vector<int> v{1}; s.add(grows(v)); return 0; } // expected-error {{a coroutine that uses what 'v' points to is stored in what 'add' keeps, which may outlive it [weavec-safe:escape]}}
int c4(Sched &s, std::vector<int> &v) { s.add(grows(v)); return 0; } // expected-error {{a coroutine that uses the parameter 'v' is stored in what 'add' keeps, and may go on after the call [weavec-safe:escape]}}
int c5(Sched &s, std::vector<int> &WEAVEC_ESCAPES v) { s.add(grows(v)); return 0; }
int c6() { std::vector<int> v{1}; std::vector<task<void>> ts; ts.push_back(grows(v)); int &x = v[0]; run(std::move(ts[0])); return x; } // expected-error {{'x' points into 'v', which the destructor of 'task' may change [weavec-safe:stale-borrow]}}
int c7() { std::vector<int> v{1}; auto t = std::make_unique<task<void>>(grows(v)); int &x = v[0]; run(std::move(*t)); return x; } // expected-error {{'t' points into 'v', which the destructor of 'task' may change [weavec-safe:stale-borrow]}} // expected-error {{'x' points into 'v', which the destructor of 'task' may change [weavec-safe:stale-borrow]}}
int c8() { std::vector<int> v{1}; std::optional<task<void>> t(grows(v)); int &x = v[0]; run(*std::move(t)); return x; } // expected-error {{'x' points into 'v', which the destructor of 'task' may change [weavec-safe:stale-borrow]}}
