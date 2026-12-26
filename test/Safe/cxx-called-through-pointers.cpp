// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// A function or a member function called through a pointer, by itself or by
// 'std::invoke' and 'std::mem_fn', does to its object and its arguments what its
// type says it may: a borrow into what it may change is 'call-alias' beside it,
// and ends (RFC 0053, amendment 99).

#include <functional>
#include <string>
#include <string_view>
#include <vector>
using V = std::vector<std::string>;
void a1(void (*f)(V &, const std::string &), V &v) { f(v, v.front()); } // expected-error {{'v.front()' points into 'v', which a call may change through 'v' [weavec-safe:call-alias]}}
char a2(void (*f)(V &), V &v) { std::string &s = v[0]; f(v); return s[0]; } // expected-error {{'s' was taken from 'v' before a call, which may change what 'v' owns [weavec-safe:stale-borrow]}}
void a3(void (*f)(V &, std::string_view), V &v) { f(v, v.front()); } // expected-error {{'v.front()' points into 'v', which a call may change through 'v' [weavec-safe:call-alias]}}
void a4(void (*f)(const V &, const std::string &), V &v) { f(v, v.front()); }
void a5(const std::function<void(V &, const std::string &)> &f, V &v) { f(v, v.front()); } // expected-error {{'v.front()' points into 'v', which 'operator()' may change through 'v' [weavec-safe:call-alias]}}
void a6(void (&f)(V &, const std::string &), V &v) { f(v, v.front()); } // expected-error {{'v.front()' points into 'v', which a call may change through 'v' [weavec-safe:call-alias]}}
void a7(void (*f)(V &, const V &), V &v) { f(v, v); } // expected-error {{'v' points into 'v', which a call may change through 'v' [weavec-safe:call-alias]}}
void a8(void (*f)(V &, std::string), V &v) { f(v, v.front()); }
char a9(void (*f)(V &), V &v) { std::string_view s = v[0]; f(v); return s[0]; } // expected-error {{'s' was taken from 'v' before a call, which may change what 'v' owns [weavec-safe:stale-borrow]}}
void a10(void (*f)(V *, const std::string &), V &v) { f(&v, v.front()); } // expected-error {{'v.front()' points into 'v', which a call may change through '&v' [weavec-safe:call-alias]}}
struct T { void (*op)(V &, const std::string &); };
void a11(const T &t, V &v) { t.op(v, v.front()); } // expected-error {{'v.front()' points into 'v', which a call may change through 'v' [weavec-safe:call-alias]}}
struct I { std::vector<std::string> items; int n = 0;
  void clear(const std::string &t) { items.clear(); n = t.size(); }
  void view(std::string_view t) { items.clear(); n = t.size(); }
  void copy(std::string t) { items.clear(); n = t.size(); }
  void num(int t) { items.clear(); n = t; }
  int look(const std::string &t) const { return t.size() + n; }
  using H = void (I::*)(const std::string &);
  using W = void (I::*)(std::string_view);
  void b1() { const H h = &I::clear; (this->*h)(items.front()); } // expected-error {{'this->items.front()' points into 'this object', which a call may change through 'this' [weavec-safe:call-alias]}}
  void b2() { const W h = &I::view; (this->*h)(items.front()); } // expected-error {{'this->items.front()' points into 'this object', which a call may change through 'this' [weavec-safe:call-alias]}}
  void b3() { std::invoke(&I::clear, this, items.front()); } // expected-error {{'this->items.front()' points into 'this object', which a call may change through 'this' [weavec-safe:call-alias]}}
  void b4() { std::invoke(&I::clear, *this, items.front()); } // expected-error {{'this->items.front()' points into 'this object', which a call may change through '*this' [weavec-safe:call-alias]}}
  void b5() { std::mem_fn(&I::clear)(this, items.front()); } // expected-error {{'this->items.front()' points into 'this object', which a call may change through 'this' [weavec-safe:call-alias]}}
  void b6() { std::bind_front(&I::clear, this)(items.front()); } // expected-error {{'std::bind_front(&I::clear, this)' may change 'this object', which is passed with it [weavec-safe:call-alias]}}
  void b7() { std::invoke(&I::look, this, items.front()); auto l = &I::look; (this->*l)(items.front()); }
  void b8() { auto h = &I::copy; (this->*h)(items.front()); std::invoke(&I::copy, this, items.front()); }
  void b9() { auto h = &I::num; (this->*h)(items.size()); std::invoke(&I::num, this, items.size()); }
  void b10(const std::string &x) { auto h = &I::clear; (this->*h)(x); std::string c = items.front(); (this->*h)(c); std::invoke(h, this, c); }
  void b11() { std::invoke(&I::view, this, items.front()); } // expected-error {{'this->items.front()' points into 'this object', which a call may change through 'this' [weavec-safe:call-alias]}}
  void b12() { std::bind(&I::clear, this, std::placeholders::_1)(items.front()); } // expected-error {{'std::bind(&I::clear, this, std::place...' may change 'this object', which is passed with it [weavec-safe:call-alias]}}
  void b13() { std::invoke(&I::view, this, std::string_view(items.front())); } // expected-error {{'std::string_view(this->items.front())' points into 'this object', which a call may change through 'this' [weavec-safe:call-alias]}}
};
void c1(I &i) { (i.*&I::clear)(i.items.front()); } // expected-error {{'i.items.front()' points into 'i', which 'clear' may change through 'i' [weavec-safe:call-alias]}}
void c2(I &i) { std::invoke(&I::clear, i, i.items.front()); } // expected-error {{'i.items.front()' points into 'i', which a call may change through 'i' [weavec-safe:call-alias]}}
void c3(I &i, I &j) { std::invoke(&I::clear, i, j.items.front()); auto h = &I::clear; (i.*h)(j.items.front()); }
void c4(std::vector<I> &v) { auto h = &I::clear; (v[0].*h)(v[0].items.front()); } // expected-error {{'v[0].items.front()' points into 'v', which a call may change through 'v[0]' [weavec-safe:call-alias]}}
struct D : I { void e() { std::invoke(&I::clear, this, items.front()); } }; // expected-error {{'this->items.front()' points into 'this object', which a call may change through 'this' [weavec-safe:call-alias]}}
void c5(std::function<void(I &, const std::string &)> f, I &i) { f(i, i.items.front()); } // expected-error {{'i.items.front()' points into 'i', which 'operator()' may change through 'i' [weavec-safe:call-alias]}}
void c6(I &i) { std::invoke([](I &a, const std::string &b) { a.clear(b); }, i, i.items.front()); } // expected-error {{'i.items.front()' points into 'i', which a call may change through 'i' [weavec-safe:call-alias]}}
char e1(I &i) { std::string &x = i.items[0]; std::invoke(&I::copy, i, std::string("a")); return x[0]; } // expected-error {{'x' was taken from 'i' before the call to 'invoke', which may change what 'i' owns [weavec-safe:stale-borrow]}}
char e2(I &i) { std::string &x = i.items[0]; std::invoke(&I::copy, &i, std::string("a")); return x[0]; } // expected-error {{'x' was taken from 'i' before the call to 'invoke', which may change what 'i' owns [weavec-safe:stale-borrow]}}
char e3(I &i) { std::string &x = i.items[0]; std::mem_fn(&I::copy)(&i, std::string("a")); return x[0]; } // expected-error {{'x' was taken from 'i' before the call to 'operator()', which may change what 'i' owns [weavec-safe:stale-borrow]}}
char e4(I &i) { std::string &x = i.items[0]; (i.*&I::copy)("a"); return x[0]; } // expected-error {{'x' points into 'i', which a call may have changed [weavec-safe:stale-borrow]}}
char e5(I &i) { std::string &x = i.items[0]; std::invoke(&I::look, i, std::string("a")); return x[0]; }
char e6(I &i) { std::string &x = i.items[0]; (void)std::mem_fn(&I::look)(i, std::string("a")); return x[0]; }
char f1(void (*f)(V &), V &v) { std::string_view s = v[0]; std::invoke(f, v); return s[0]; } // expected-error {{'s' was taken from 'v' before the call to 'invoke', which may change what 'v' owns [weavec-safe:stale-borrow]}}
void f2(void (*f)(std::string_view), V &v) { f(v[0] + "a"); std::string t = "x"; f(t); }
std::string_view f3(std::string_view (*f)(std::string_view), V &v) { std::string t = v[0] + "a"; auto r = f(t); return r; } // expected-error {{what is returned points into 't', which does not outlive the function [weavec-safe:escape]}}
std::size_t f4(void (*f)(V), V v) { f(std::move(v)); return v.size(); } // expected-error {{'v' is used after it was moved [weavec-safe:owner-moved]}}
std::size_t f5(void (*f)(V), V v) { f(v); return v.size(); }
void f6(void (*f)(V &, V &), V &v, V &w) { f(v, w); }
void f7(void (*f)(V &, V &), V &v) { f(v, v); } // expected-error {{'v' points into 'v', which a call may change through 'v' [weavec-safe:call-alias]}}
void f8(int (*f)(const std::string &, const std::string &), V &v) { f(v[0], v[1]); f(v[0], v[0]); }
void f9(void (*f)(int &, const V &), V &v, int n) { f(n, v); }
