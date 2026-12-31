// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// A call of an object that has a view of `v` and a callable changes what the
// callable changes, and not `v` (RFC 0053, amendment 253): who gave it both
// answered for that.
#include <weavec.h>
#include <functional>
#include <string>
#include <utility>
#include <vector>
using V = std::vector<int>; using F = std::function<void(int)>;
class R { public: const V &all() const { ++asked; return v; } void add(int i) { v.push_back(i); } private: V v; mutable int asked = 0; mutable std::vector<std::string> log; };
class A { public: A(const R &v, F f) : m(v), f(std::move(f)) {} void set(F g) { f = std::move(g); } int go() { int n = 0; for (int c : m.all()) { if (f) f(c); n += c; } return n; } private: const R &m; F f; };
int a1() { R v; int k = 0; A a(v, [&k](int c) { k += c; }); int n = 0; for (int c : v.all()) n += a.go() + c; return n + k; }
int a2() { R v; V w; A a(v, [&w](int c) { w.push_back(c); }); int n = 0; for (int c : v.all()) n += a.go() + c; return n + (int)w.size(); }
int a3() { R v; V w; A a(v, [&w](int c) { w.push_back(c); }); int n = 0; for (int c : w) n += a.go() + c; return n; } // expected-error {{the loop over 'w' continues after the call to 'go', which may call the lambda, which changes 'w' [weavec-safe:stale-borrow]}}
int a4() { R v; V w; A a(v, nullptr); a.set([&w](int c) { w.push_back(c); }); int n = 0; for (int c : w) n += a.go() + c; return n; } // expected-error {{the loop over 'w' continues after the call to 'go', which may call the lambda, which changes 'w' [weavec-safe:stale-borrow]}}
int a5() { R v, w; A a(v, nullptr); a.set([&w](int c) { w.add(c); }); int n = 0; for (int c : w.all()) n += a.go() + c; return n; } // expected-error {{the loop over 'w.all()' continues after the call to 'go', which may call the lambda, which changes 'w' [weavec-safe:stale-borrow]}}
int a6() { R v, w; A a(v, [&w](int c) { w.add(c); }); int n = 0; for (int c : v.all()) n += a.go() + c; return n; }
int a7() { R v, w; F f = [&w](int c) { w.add(c); }; A a(v, f); int n = 0; for (int c : w.all()) n += a.go() + c; return n; } // expected-error {{the loop over 'w.all()' continues after the call to 'go', which may call the lambda, which changes 'w' [weavec-safe:stale-borrow]}}
