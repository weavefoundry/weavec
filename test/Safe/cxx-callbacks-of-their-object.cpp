// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 186: a callable that captures the object which keeps it.
// Where the object runs it, the rules ask what it changes, member by member;
// and it goes nowhere that outlives what it captured.
#include <algorithm>
#include <cstdio>
#include <deque>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
namespace uses {
void use(std::string_view v) { std::printf("%.*s", (int)v.size(), v.data()); }
using Fn = std::function<void()>;
struct O { std::vector<Fn> on; std::string a, b; std::vector<std::string> log; int n = 0; std::map<std::string, Fn> named; std::vector<std::string_view> seen;
  void add(Fn f) { on.push_back(std::move(f)); }
  void r1() { for (auto &f : on) f(); }
  void r2() { std::string_view v = a; r1(); use(v); }
  void r3() { std::string v = a; r1(); use(v); }
  void r4() { a += "x"; r1(); a += "y"; }
  void r5() { for (auto &s : log) { r1(); use(s); } }
  void r6() { for (auto &s : log) use(s); r1(); }
  void r7() { const auto &s = a; for (auto &f : on) { f(); use(s); } }
  void r8() { auto copy = on; for (auto &f : copy) f(); }
  void r9() { std::string_view v; v = a; r1(); use(v); }
  void s1() { const std::string *p = &a; r1(); use(*p); }
  void s2() { std::vector<std::string_view> t; t.push_back(a); r1(); use(t[0]); }
  void s4() { auto it = log.begin(); r1(); if (it != log.end()) use(*it); }
  void s5() { helper(a); }
  void s6() { helper(std::string(a)); }
  void helper(const std::string &s) { r1(); use(s); }
  const std::string &get() const { return a; }
  void s7() { const auto &s = get(); r1(); use(s); }
  void s8() { use(get()); r1(); use(get()); }
  void t1() { if (a.empty()) return; r1(); if (!a.empty()) r1(); }
  void t2() { std::optional<std::string_view> v = a; r1(); use(*v); }
  void t3() { struct { std::string_view v; } l{a}; r1(); use(l.v); }
  void t4() { auto v = std::string_view(a).substr(1); r1(); use(v); }
  void t5() { auto l = [&s = a] { use(s); }; r1(); l(); }
  void t6() { auto f = on[0]; f(); }
  void t7() { while (n-- > 0) { r1(); log.push_back(a); } }
  void t8() { std::string &s = a; s += "x"; r1(); s += "y"; }
  void t9() { auto &[x, y] = *pair; r1(); use(x); }
  std::unique_ptr<std::pair<std::string, int>> pair = std::make_unique<std::pair<std::string, int>>();
  virtual void w1() { r1(); }
  void w2();
};
void free1(O &o) { o.r1(); }
void free2(O &o) { std::string_view v = o.a; o.r1(); use(v); }
void free3(O &o) { auto &s = o; std::string_view v = s.a; o.r1(); use(v); }
void free4(O *o) { std::string_view v = o->a; o->r1(); use(v); } // expected-error {{'v' was taken from 'o' before the call to 'r1', which may call 'o', which may change what 'o' holds, 'o' [weavec-safe:stale-borrow]}}
void free5(O *o) { o->r1(); }
#define T(NAME, CALL) void NAME() { O o; o.add([&] { o.a = "z"; }); CALL; }
T(m1, o.r1())
T(m2, o.r2()) // expected-error {{a callable that 'o' holds changes 'o.a', which 'r2' may use while it runs one [weavec-safe:call-alias]}}
T(m3, o.r3())
T(m4, o.r4())
T(m5, o.r5())
T(m6, o.r6())
T(m7, o.r7()) // expected-error {{a callable that 'o' holds changes 'o.a', which 'r7' may use while it runs one [weavec-safe:call-alias]}}
T(m8, o.r8())
T(m9, o.r9()) // expected-error {{a callable that 'o' holds changes 'o.a', which 'r9' may use while it runs one [weavec-safe:call-alias]}}
T(n1, o.s1()) // expected-error {{a callable that 'o' holds changes 'o.a', which 's1' may use while it runs one [weavec-safe:call-alias]}}
T(n2, o.s2()) // expected-error {{a callable that 'o' holds changes 'o.a', which 's2' may use while it runs one [weavec-safe:call-alias]}}
T(n4, o.s4())
T(n5, o.s5()) // expected-error {{a callable that 'o' holds changes 'o.a', which 's5' may use while it runs one [weavec-safe:call-alias]}}
T(n6, o.s6())
T(n7, o.s7()) // expected-error {{a callable that 'o' holds changes 'o.a', which 's7' may use while it runs one [weavec-safe:call-alias]}}
T(n8, o.s8())
T(o1, o.t1())
T(o2, o.t2()) // expected-error {{a callable that 'o' holds changes 'o.a', which 't2' may use while it runs one [weavec-safe:call-alias]}}
T(o3, o.t3()) // expected-error {{a callable that 'o' holds changes 'o.a', which 't3' may use while it runs one [weavec-safe:call-alias]}}
T(o4, o.t4()) // expected-error {{a callable that 'o' holds changes 'o.a', which 't4' may use while it runs one [weavec-safe:call-alias]}}
T(o5, o.t5()) // expected-error {{a callable that 'o' holds changes 'o.a', which 't5' may use while it runs one [weavec-safe:call-alias]}}
T(o6, o.t6())
T(o7, o.t7())
T(o8, o.t8()) // expected-error {{a callable that 'o' holds changes 'o.a', which 't8' may use while it runs one [weavec-safe:call-alias]}}
T(o9, o.w1()) // expected-error {{a callable that 'o' holds changes 'o.a', which 'w1' may use while it runs one [weavec-safe:call-alias]}}
T(p1, o.w2()) // expected-error {{a callable that 'o' holds changes 'o.a', which 'w2' may use while it runs one [weavec-safe:call-alias]}}
T(p2, free1(o))
T(p3, free2(o)) // expected-error {{a callable that 'o' holds changes 'o.a', which 'free2' may use while it runs one [weavec-safe:call-alias]}}
T(p4, free3(o)) // expected-error {{a callable that 'o' holds changes 'o.a', which 'free3' may use while it runs one [weavec-safe:call-alias]}}
T(p5, free4(&o)) // expected-error {{a callable that 'o' holds changes 'o.a', which 'free4' may use while it runs one [weavec-safe:call-alias]}}
T(p6, free5(&o))
#define L(NAME, CALL) void NAME() { O o; o.add([&] { o.log.push_back("z"); }); CALL; }
L(q1, o.r1())
L(q2, o.r5()) // expected-error {{a callable that 'o' holds changes 'o.log', which 'r5' may use while it runs one [weavec-safe:call-alias]}}
L(q3, o.r6())
L(q4, o.s4()) // expected-error {{a callable that 'o' holds changes 'o.log', which 's4' may use while it runs one [weavec-safe:call-alias]}}
L(q5, o.t7())
#define K(NAME, CALL) void NAME() { O o; o.add([&] { o.on.clear(); }); CALL; }
K(k1, o.r1()) // expected-error {{a callable that 'o' holds changes 'o.on', which 'r1' may use while it runs one [weavec-safe:call-alias]}}
K(k2, o.r8())
K(k3, o.t6())
K(k4, free1(o)) // expected-error {{a callable that 'o' holds changes 'o.on', which 'free1' may use while it runs one [weavec-safe:call-alias]}}
#define P(NAME, CALL) void NAME() { O o; o.add([&] { o.pair.reset(); }); CALL; }
P(l1, o.t9()) // expected-error {{a callable that 'o' holds changes 'o.pair', which 't9' may use while it runs one [weavec-safe:call-alias]}}
P(l2, o.r2())
#define A(NAME, CALL) void NAME() { O o; o.add([&] { o.add([] {}); }); CALL; }
A(a1, o.r1()) // expected-error {{a callable that 'o' holds changes 'o.on', which 'r1' may use while it runs one [weavec-safe:call-alias]}}
A(a2, o.r8())
#define N(NAME, CALL) void NAME() { O o; o.add([&] { ++o.n; use(o.a); }); CALL; }
N(b1, o.r1())
N(b2, o.r2())
N(b3, o.w2())
void c1() { O o; o.add([&] { o.a = "q"; }); std::string_view v = o.a; o.r1(); use(v); } // expected-error {{'v' was taken from 'o' before the call to 'r1', which may call the lambda, which changes 'o' [weavec-safe:stale-borrow]}}
void c2() { O o; o.add([&] { o.a = "q"; }); auto &s = o.a; o.r1(); use(s); }
void c3() { O o; O &q = o; q.add([&] { q.a = "q"; }); q.r2(); } // expected-error {{'[&] { q.a = "q"; }' points into 'o', which 'add' may change through 'q' [weavec-safe:call-alias]}} // expected-error {{the lambda is kept by what 'add' keeps and captures 'q' by reference [weavec-safe:escape]}}
void c4() { auto o = std::make_unique<O>(); o->add([&] { o->a = "q"; }); o->r2(); } // expected-error {{the lambda is kept by what 'add' keeps and captures 'o' by reference [weavec-safe:escape]}}
void c5() { auto o = std::make_unique<O>(); o->add([&] { o.reset(); }); o->r1(); } // expected-error {{the lambda is kept by what 'add' keeps and captures 'o' by reference [weavec-safe:escape]}}
void c6() { auto o = std::make_unique<O>(); o->add([&] { o->a = "q"; }); o->r1(); } // expected-error {{the lambda is kept by what 'add' keeps and captures 'o' by reference [weavec-safe:escape]}}
void c7() { O o; O *p = &o; o.add([p] { p->a = "q"; }); o.r2(); } // expected-error {{a callable that 'o' holds changes 'o.a', which 'r2' may use while it runs one [weavec-safe:call-alias]}}
void c8() { std::vector<O> v(2); v[0].add([&] { v[1].a = "q"; }); v[0].r2(); } // expected-error {{the lambda is kept by what 'add' keeps and captures 'v' by reference [weavec-safe:escape]}}
void c9() { std::vector<O> v(2); v[0].add([&] { v.clear(); }); v[0].r1(); } // expected-error {{the lambda is kept by what 'add' keeps and captures 'v' by reference [weavec-safe:escape]}}

}
namespace pointers {
void use(std::string_view v) { std::printf("%.*s", (int)v.size(), v.data()); }
using Fn = std::function<void()>;
struct O { std::vector<Fn> on; std::string a; 
  void add(Fn f) { on.push_back(std::move(f)); }
  void set(std::string s) { a = std::move(s); }
  void r1() { for (auto &f : on) f(); }
  void r2() { std::string_view v = a; r1(); use(v); } };
void c3() { O o; O &q = o; q.add([&] { q.a = "q"; }); q.r2(); } // expected-error {{'[&] { q.a = "q"; }' points into 'o', which 'add' may change through 'q' [weavec-safe:call-alias]}} // expected-error {{the lambda is kept by what 'add' keeps and captures 'q' by reference [weavec-safe:escape]}}
void c4() { auto o = std::make_unique<O>(); o->add([&] { o->a = "q"; }); o->r2(); } // expected-error {{a callable that 'o' holds changes 'o.a', which 'r2' may use while it runs one [weavec-safe:call-alias]}}
void c5() { auto o = std::make_unique<O>(); o->add([&] { o.reset(); }); o->r1(); } // expected-error {{what 'o' holds may change 'o' while it runs [weavec-safe:call-alias]}}
void c6() { auto o = std::make_unique<O>(); o->add([&] { o->a = "q"; }); o->r1(); }
void c7() { O o; O *p = &o; o.add([p] { p->a = "q"; }); o.r2(); } // expected-error {{a callable that 'o' holds changes 'o.a', which 'r2' may use while it runs one [weavec-safe:call-alias]}}
void c8() { O o; O *p = &o; o.add([p] { p->a = "q"; }); o.r1(); }
void c9() { O o; O *p = &o; o.add([p] { p->set("q"); }); o.r1(); }
void d1() { O o; O *p = &o; o.add([p] { p->set("q"); }); o.r2(); } // expected-error {{a callable that 'o' holds changes 'o.a', which 'r2' may use while it runs one [weavec-safe:call-alias]}}
void d2() { O o; O *p = &o; o.add([p] { *p = O{}; }); o.r1(); } // expected-error {{what 'o' holds may change 'o' while it runs [weavec-safe:call-alias]}}
void d3() { O o; O &q = o; o.add([&q] { q.set("a"); }); o.r1(); }
void d4() { O o; auto l = [&] { o.on.clear(); }; o.add(l); o.r1(); } // expected-error {{a callable that 'o' holds changes 'o.on', which 'r1' may use while it runs one [weavec-safe:call-alias]}}
void d5() { O o; Fn l = [&] { o.on.clear(); }; o.add(l); o.r1(); } // expected-error {{a callable that 'o' holds changes 'o.on', which 'r1' may use while it runs one [weavec-safe:call-alias]}}
void d6() { O o; O b; o.add([&] { b.on.clear(); }); b.add([&] { o.r1(); }); b.r1(); } // expected-error {{a callable that 'b' holds changes 'b.on', which 'r1' may use while it runs one [weavec-safe:call-alias]}}
void d7() { O o; O b; o.add([&] { b.set("x"); }); b.add([&] { o.r1(); }); b.r1(); }
void d8() { O o; O b; o.add([&] { b.set("x"); }); b.add([&] { o.r1(); }); b.r2(); } // expected-error {{a callable that 'b' holds changes 'b.a', which 'r2' may use while it runs one [weavec-safe:call-alias]}}
void d9() { std::vector<std::unique_ptr<O>> v; v.push_back(std::make_unique<O>()); v[0]->add([&] { v[0]->a = "x"; }); v[0]->r2(); } // expected-error {{what 'v[0]' holds may change 'v' while it runs [weavec-safe:call-alias]}}
void e1() { std::vector<std::unique_ptr<O>> v; v.push_back(std::make_unique<O>()); v[0]->add([&] { v.clear(); }); v[0]->r1(); } // expected-error {{what 'v[0]' holds may change 'v' while it runs [weavec-safe:call-alias]}}
O e2() { O o; o.add([&] { o.set("a"); }); o.r1(); return o; } // expected-error {{'o' holds a borrow of 'o' and is returned [weavec-safe:escape]}}
void e3(O &out) { O o; o.add([&] { o.set("a"); }); out = o; } // expected-error {{a borrow of 'o' is stored in 'out', which outlives it [weavec-safe:escape]}}
void e4() { O o; { std::string t; o.add([&] { t += "x"; }); } o.r1(); } // expected-error {{'o' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
void e5() { O o; o.add([&] { o.set("a"); }); O c = o; c.r1(); }
void e6() { O c; { O o; o.add([&] { o.set("a"); }); c = o; } c.r1(); } // expected-error {{'c' points into 'o', whose lifetime has ended [weavec-safe:stale-borrow]}}
struct Z { O o; std::string s; void go() { o.add([this] { s += "x"; }); std::string_view v = s; o.r1(); use(v); } }; // expected-error {{the lambda is kept by what 'add' keeps and captures 'this' [weavec-safe:escape]}}

}
namespace local {
void use(std::string_view v) { std::printf("%.*s", (int)v.size(), v.data()); }
struct Obs { std::vector<std::function<void(std::string_view)>> fs; std::string cur; int n = 0;
  void fire() { for (auto &f : fs) f(cur); } void add(std::function<void(std::string_view)> f) { fs.push_back(std::move(f)); }
  void clear() { fs.clear(); } void bump() { ++n; } };
void a1() { Obs o; o.fs.push_back([&](std::string_view v) { o.cur.clear(); use(v); }); o.fire(); } // expected-error {{a callable that 'o' holds changes 'o.cur', which 'fire' may use while it runs one [weavec-safe:call-alias]}}
void a2() { Obs o; o.fs.push_back([&](std::string_view) { o.fs.clear(); }); o.fire(); } // expected-error {{a callable that 'o' holds changes 'o.fs', which 'fire' may use while it runs one [weavec-safe:call-alias]}}
void a3() { Obs o; o.add([&](std::string_view) { o.fs.clear(); }); o.fire(); } // expected-error {{a callable that 'o' holds changes 'o.fs', which 'fire' may use while it runs one [weavec-safe:call-alias]}}
void a4() { Obs o; o.add([&](std::string_view) { o.clear(); }); o.fire(); } // expected-error {{a callable that 'o' holds changes 'o.fs', which 'fire' may use while it runs one [weavec-safe:call-alias]}}
void a5() { Obs o; o.add([&](std::string_view) { o.bump(); }); o.fire(); }
void a6() { Obs o; o.add([&](std::string_view) { ++o.n; }); o.fire(); }
void a7() { Obs o; o.add([&](std::string_view) { o.add([](std::string_view) {}); }); o.fire(); } // expected-error {{a callable that 'o' holds changes 'o.fs', which 'fire' may use while it runs one [weavec-safe:call-alias]}}
void a8() { Obs o; for (int i = 0; i < 3; ++i) o.add([&](std::string_view) { o.clear(); }); for (auto &f : o.fs) f("x"); } // expected-error {{the loop over 'o.fs' continues after the call to 'operator*', which may call the lambda, which changes 'o' [weavec-safe:stale-borrow]}} // expected-error {{what 'f' holds may change 'o.fs' while it runs [weavec-safe:call-alias]}}
void a9() { std::vector<std::function<void()>> v; v.push_back([&] { v.clear(); }); v[0](); } // expected-error {{what 'v[0]' holds may change 'v' while it runs [weavec-safe:call-alias]}}
void b1() { std::vector<std::function<void()>> v; v.push_back([&] { v.clear(); }); for (auto &f : v) f(); } // expected-error {{the loop over 'v' continues after the call to 'operator*', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}} // expected-error {{what 'f' holds may change 'v' while it runs [weavec-safe:call-alias]}}
void b2() { std::function<void()> f; f = [&] { f = nullptr; }; f(); } // expected-error {{what 'f' holds may change 'f' while it runs [weavec-safe:call-alias]}}
void b3() { std::function<int(int)> f; f = [&](int n) { return n ? f(n - 1) : 0; }; f(3); }
void b4() { std::map<std::string, std::function<void()>> m; m["a"] = [&] { m.erase("a"); }; m["a"](); } // expected-error {{what 'm["a"]' holds may change 'm' while it runs [weavec-safe:call-alias]}}
void b5() { std::map<std::string, std::function<void()>> m; m["a"] = [&] { m["b"] = [] {}; }; m["a"](); } // expected-error {{what 'm["a"]' holds may change 'm' while it runs [weavec-safe:call-alias]}}
void b6() { std::vector<std::function<void()>> v; v.push_back([&] { v.push_back([] {}); }); auto f = v[0]; f(); }
struct S2 { std::function<void()> f; std::string s; };
void b7() { S2 s; s.f = [&] { s.s += "x"; }; s.f(); }
void b8() { S2 s; s.f = [&] { s.s += "x"; }; std::string_view v = s.s; s.f(); use(v); } // expected-error {{'v' was taken from 's' before the call of 's.f', which may change what 's.f' holds, 's' [weavec-safe:stale-borrow]}}
void b9() { S2 s; s.f = [&] { s.f = nullptr; }; s.f(); } // expected-error {{what 's.f' holds may change 's.f' while it runs [weavec-safe:call-alias]}}
void c1() { S2 s; s.f = [&] { s = S2{}; }; s.f(); } // expected-error {{what 's.f' holds may change 's.f' while it runs [weavec-safe:call-alias]}}
void c2() { auto s = std::make_unique<S2>(); s->f = [&] { s.reset(); }; s->f(); } // expected-error {{what 's->f' holds may change 's' while it runs [weavec-safe:call-alias]}}
void c3() { auto s = std::make_shared<S2>(); s->f = [&] { s.reset(); }; s->f(); } // expected-error {{the lambda is kept by 's->f' and captures 's' by reference [weavec-safe:escape]}} // expected-error {{'s->f' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
void run(S2 &s) { s.f(); }
void c4() { S2 s; s.f = [&] { s.f = nullptr; }; run(s); } // expected-error {{a callable that 's' holds changes 's.f', which 'run' may use while it runs one [weavec-safe:call-alias]}}
void run2(S2 &s, const std::string &t) { s.f(); use(t); }
void c5() { S2 s; s.f = [&] { s.s += "abc"; }; run2(s, s.s); } // expected-error {{'s' may change 's', which is passed with it [weavec-safe:call-alias]}}
void c6() { S2 s; std::string t; s.f = [&] { t += "abc"; }; run2(s, t); } // expected-error {{'s' may change 't', which is passed with it [weavec-safe:call-alias]}}
void c7() { S2 s; std::string t; s.f = [&] { t += "abc"; }; run2(s, s.s); }

}
namespace buttons {
struct Button { std::vector<std::function<void()>> on; std::string label; int n = 0;
  void onClick(std::function<void()> f) { on.push_back(std::move(f)); }
  void now(std::function<void()> f) { on.clear(); f(); }
  void setLabel(std::string s) { label = std::move(s); }
  void click() { for (auto &f : on) f(); } };
void ok1() { Button b; b.onClick([&] { b.setLabel("x"); }); }
void ok2() { Button b; b.onClick([&] { b.setLabel("x"); }); b.click(); }
void ok3() { Button b; int n = 0; b.onClick([&] { ++n; b.setLabel("x" + std::to_string(n)); }); b.click(); b.onClick([&n] { ++n; }); b.click(); }
void bad1() { Button b; b.now([&] { b.on.clear(); }); } // expected-error {{'[&] { b.on.clear(); }' points into 'b', which 'now' may change [weavec-safe:call-alias]}}
void bad2() { Button b; b.onClick([&] { b.on.clear(); }); b.click(); } // expected-error {{a callable that 'b' holds changes 'b.on', which 'click' may use while it runs one [weavec-safe:call-alias]}}

}
namespace owned {
struct S2 { std::function<void()> f; std::string s; int n = 0; };
std::unique_ptr<S2> b1(int &k) { auto s = std::make_unique<S2>(); s->f = [&] { ++k; }; return s; } // expected-error {{what is returned may hold a borrow of 'k', and its type 'std::unique_ptr<owned::S2>' does not show it [weavec-safe:escape]}}
std::unique_ptr<S2> b2() { auto s = std::make_unique<S2>(); int k = 0; s->f = [&] { ++k; }; return s; } // expected-error {{'s' holds a borrow of 'k' and is returned [weavec-safe:escape]}}
std::unique_ptr<S2> b3() { auto s = std::make_unique<S2>(); s->f = [&] { ++s->n; }; return s; } // expected-error {{'s' holds a borrow of 's' and is returned [weavec-safe:escape]}}
std::unique_ptr<S2> b4() { auto s = std::make_unique<S2>(); s->f = [&s] { ++s->n; }; s->f(); return s; } // expected-error {{'s' holds a borrow of 's' and is returned [weavec-safe:escape]}}
void b5(std::unique_ptr<S2> &o) { auto s = std::make_unique<S2>(); s->f = [&s] { ++s->n; }; o = std::move(s); } // expected-error {{a borrow of 's' is stored in 'o', which outlives it [weavec-safe:escape]}}
void b6(std::vector<std::unique_ptr<S2>> &o) { auto s = std::make_unique<S2>(); s->f = [&s] { ++s->n; }; o.push_back(std::move(s)); } // expected-error {{a borrow of 's' is stored in 'o', which outlives it [weavec-safe:escape]}}
void b7(std::unique_ptr<S2> &o) { auto s = std::make_unique<S2>(); s->f = [&s] { ++s->n; }; std::swap(o, s); } // expected-error {{a borrow of 's' is stored in 'o', which outlives it [weavec-safe:escape]}}
void b8() { auto s = std::make_unique<S2>(); s->f = [&s] { ++s->n; }; s->f(); }
std::unique_ptr<S2> b9() { auto s = std::make_unique<S2>(); s->f = [&s] { ++s->n; }; return std::make_unique<S2>(*s); } // expected-error {{'std::make_unique<S2>(*s)' holds a borrow of 's' and is returned [weavec-safe:escape]}}
std::unique_ptr<S2> c1() { auto s = std::make_unique<S2>(); s->f = [p = s.get()] { ++p->n; }; return s; }
std::unique_ptr<S2> c2() { auto s = std::make_unique<S2>(); s->f = [p = &*s] { ++p->n; }; s->f(); return s; }
void c3(std::unique_ptr<S2> s) { s->f = [&s] { ++s->n; }; } 
void c4(std::unique_ptr<S2> &s) { s->f = [&s] { ++s->n; }; } // expected-error {{the lambda is kept by 's->f' and captures 's' by reference [weavec-safe:escape]}}
std::vector<std::function<void()>> c5() { auto s = std::make_unique<std::vector<std::function<void()>>>(); s->push_back([&s] { s->pop_back(); }); return std::move(*s); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}

}
namespace loops {
class Loop {
public:
  void post(std::function<void()> f) { ready.push_back(std::move(f)); }
  void stop() { stopped = true; }
  void run() {
    while (!ready.empty() && !stopped) {
      const std::function<void()> next = std::move(ready.front());
      ready.pop_front();
      next();
    }
  }
  void runs() { for (const auto &f : ready) f(); }
  void takes() { auto now = std::move(ready); ready.clear(); for (const auto &f : now) f(); }
  void takes2() { std::deque<std::function<void()>> now; now.swap(ready); for (const auto &f : now) f(); }
  void takes3() { auto now = std::exchange(ready, {}); for (const auto &f : now) f(); }
  void byIndex() { for (std::size_t i = 0; i < ready.size(); ++i) ready[i](); }
  void byCopy() { for (std::size_t i = 0; i < ready.size(); ++i) { auto f = ready[i]; f(); } }
private:
  std::deque<std::function<void()>> ready;
  bool stopped = false;
};
void runs() { int n = 0;
  Loop loop;
  loop.post([&] { ++n; loop.stop(); }); loop.post([&] { loop.post([] {}); });
  loop.run();
  loop.takes();
  loop.takes2();
  loop.takes3();
  loop.byCopy();
  std::cout << n << '\n';
}
void one() { Loop loop; loop.post([&] { loop.post([] {}); }); loop.runs(); } // expected-error {{a callable that 'loop' holds changes 'loop.ready', which 'runs' may use while it runs one [weavec-safe:call-alias]}}
void two() { Loop loop; loop.post([&] { loop.post([] {}); }); loop.byIndex(); } // expected-error {{a callable that 'loop' holds changes 'loop.ready', which 'byIndex' may use while it runs one [weavec-safe:call-alias]}}
void three() { Loop loop; loop.post([&] { loop.stop(); }); loop.runs(); }

}
namespace references {
void use(std::string_view v) { std::printf("%.*s", (int)v.size(), v.data()); }
template <class F> void run(F f) { f(); }
struct R { std::string &v; std::string own;
  void flip() { v = "abc"; } void mine() { own = "abc"; }
  void a1() { std::string_view s = v; run([this] { flip(); }); use(s); } // expected-error {{'s' was taken from 'v' before the call to 'run', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
  void a2() { std::string_view s = v; run([this] { v = "x"; }); use(s); } // expected-error {{'s' was taken from 'v' before the call to 'run', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
  void a3() { std::string_view s = v; auto l = [this] { flip(); }; l(); use(s); } // expected-error {{'s' was taken from 'v' before the call of 'l', which changes 'v' [weavec-safe:stale-borrow]}}
  void a4() { std::string_view s = v; flip(); use(s); } // expected-error {{'s' points into 'v', which the call to 'flip' may reach through its object [weavec-safe:stale-borrow]}}
  void a5() { std::string_view s = v; run([this] { mine(); }); use(s); }
  void a6() { std::string_view s = own; run([this] { mine(); }); use(s); } // expected-error {{'s' was taken from 'own' before the call to 'run', which may call the lambda, which changes 'own' [weavec-safe:stale-borrow]}}
  void a7() { std::string_view s = own; run([this] { flip(); }); use(s); }
  void a8() { for (char c : v) { run([this] { flip(); }); use(std::string_view(&c, 1)); } } // expected-error {{the loop over 'this->v' continues after the call to 'run', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
  template <class F> void each(F f) { for (char c : v) f(c); } // expected-error {{the loop over 'this->v' continues after the call to the lambda, which may change 'v' through 'f' [weavec-safe:stale-borrow]}}
  void a9() { each([this](char) { flip(); }); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
};
void b1(std::string &t) { R r{t, ""}; std::string_view s = t; run([&] { r.flip(); }); use(s); } // expected-error {{'s' was taken from 't' before the call to 'run', which may call the lambda, which changes 't' [weavec-safe:stale-borrow]}}
void b2(std::string &t) { R r{t, ""}; std::string_view s = t; run([&] { r.mine(); }); use(s); } // expected-error {{'s' was taken from 't' before the call to 'run', which may call the lambda, which changes 't' [weavec-safe:stale-borrow]}}
void b3(std::string &t) { R r{t, ""}; std::string_view s = r.own; run([&] { r.mine(); }); use(s); } // expected-error {{'s' was taken from 'r' before the call to 'run', which may call the lambda, which changes 'r' [weavec-safe:stale-borrow]}}
void b4(std::string &t) { R r{t, ""}; std::string_view s = r.own; run([&] { r.flip(); }); use(s); } // expected-error {{'s' was taken from 'r' before the call to 'run', which may call the lambda, which changes 'r' [weavec-safe:stale-borrow]}}
void b5(std::string &t) { R r{t, ""}; std::string_view s = r.v; run([&] { r.flip(); }); use(s); } // expected-error {{'s' was taken from 't' before the call to 'run', which may call the lambda, which changes 't' [weavec-safe:stale-borrow]}}

}
