// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendments 232 and 233: an object with a callable passed beside what
// the callable changes, to functions that call it by one of theirs.
#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
struct Context { std::vector<int> v; };
struct State { std::string name; std::function<void(Context &)> f; State *next = nullptr; void go(Context &c) const { if (f) f(c); } };
void two(State &t, State &u, Context &c) { const std::string &r = u.name; t.go(c); (void)r.size(); }
void two2(State &t, const std::string &r, Context &c) { t.go(c); (void)r.size(); }
void pass(State &t, State &u, Context &c) { two(t, u, c); }
void b1() { State a, b; Context c; a.f = [&](Context &) { b.name.clear(); }; two(a, b, c); } // expected-error {{a callable in 'a' may change 'b', which is passed with it [weavec-safe:call-alias]}}
void b2() { State a, b; Context c; a.f = [&](Context &) { b.name.clear(); }; two2(a, b.name, c); } // expected-error {{a callable in 'a' may change 'b', which is passed with it [weavec-safe:call-alias]}}
void b3() { State a, b; Context c; b.name = "x"; std::vector<std::string> v(2); a.f = [&](Context &) { v.clear(); }; two2(a, v[0], c); } // expected-error {{a callable in 'a' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void b4() { State a, b; Context c; a.f = [&](Context &) { b.name.clear(); }; pass(a, b, c); } // expected-error {{a callable in 'a' may change 'b', which is passed with it [weavec-safe:call-alias]}}
void b5() { State a; Context c; a.f = [](Context &k) { k.v.clear(); }; std::vector<int> &w = c.v; w.push_back(1); int &x = c.v[0]; a.go(c); x = 1; } // expected-error {{'x' was taken from 'c' before the call to 'go', which may change what 'c' owns [weavec-safe:stale-borrow]}}
struct Span { std::span<std::string> s; std::function<void(Context &)> f; void go(Context &c) { s[0].clear(); if (f) f(c); } };
void three(Span &t, const std::string &r, Context &c) { const char *p = r.c_str(); t.go(c); (void)p[0]; }
void b6() { std::vector<std::string> v(2); Span s{v, {}}; Context c; three(s, v[0], c); } // expected-error {{a callable in 's' may change 'v', which is passed with it [weavec-safe:call-alias]}}
