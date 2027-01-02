// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 200: a call may call the lambda that it is given more than
// once, and the second call uses what the first one ended.
#include <algorithm>
#include <string_view>
#include <functional>
#include <string>
#include <vector>
using V = std::vector<int>;
void run2(const std::function<void()> &f) { f(); f(); }
template <class F> void runs(int n, const F &f) { for (int i = 0; i < n; ++i) f(); }
template <class F> void runi(int n, const F &f) { for (int i = 0; i < n; ++i) f(i); }
template <class F> void once(const F &f) { f(); }
void a1(const V &w) { V v{1}; int &x = v[0]; std::for_each(w.begin(), w.end(), [&v, &x](int) { v.push_back(x); }); } // expected-error {{'x' was taken from 'v', which the lambda changes each time that 'for_each' calls it [weavec-safe:stale-borrow]}}
void a2() { V v{1}; int &x = v[0]; run2([&v, &x] { v.push_back(x); }); } // expected-error {{'x' was taken from 'v', which the lambda changes each time that 'run2' calls it [weavec-safe:stale-borrow]}}
void a3() { V v{1}; int &x = v[0]; runs(3, [&v, &x] { v.push_back(x); }); } // expected-error {{'x' was taken from 'v', which the lambda changes each time that 'runs' calls it [weavec-safe:stale-borrow]}}
void a4() { V v{1}; int &x = v[0]; runs(3, [&] { v.push_back(x); }); } // expected-error {{'x' was taken from 'v', which the lambda changes each time that 'runs' calls it [weavec-safe:stale-borrow]}}
void a5() { V v{1}; int &x = v[0]; once([&] { v.push_back(x); }); }
void a6() { V v{1}; int &x = v[0]; auto f = [&] { v.push_back(x); }; f(); }
void a7() { V v{1}; int &x = v[0]; auto f = [&] { v.push_back(x); }; for (int i = 0; i < 3; ++i) f(); } // expected-error {{'f' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
void a8() { V v{1}; int *p = &v[0]; runs(3, [&v, p] { v.push_back(*p); }); } // expected-error {{'p' was taken from 'v', which the lambda changes each time that 'runs' calls it [weavec-safe:stale-borrow]}}
void a9() { V v{1}; auto it = v.begin(); runs(3, [&v, &it] { it = v.erase(it); }); }
void b1() { V v{1}; auto it = v.begin(); runs(3, [&v, it] { v.erase(it); }); } // expected-error {{'it' was taken from 'v', which the lambda changes each time that 'runs' calls it [weavec-safe:stale-borrow]}}
void b2() { V v{1}; int *p = &v[0]; runi(3, [&](int i) { v.push_back(i); p = &v[0]; }); }
void b3() { V v{1}; int *p = &v[0]; runi(3, [&](int i) { v.push_back(*p); p = &v[0]; }); }
void b4() { std::string s = "a"; std::string_view w = s; runi(3, [&](int) { s += w; }); } // expected-error {{'w' was taken from 's', which the lambda changes each time that 'runi' calls it [weavec-safe:stale-borrow]}}
void b5(V &v) { const int &x = v[0]; runs(3, [&] { v.push_back(x); }); } // expected-error {{'x' was taken from 'v', which the lambda changes each time that 'runs' calls it [weavec-safe:stale-borrow]}}
void b6() { std::vector<V> v{{1}}; V &x = v[0]; runs(3, [&] { x.push_back((int)v.size()); }); }
void b7() { V v{1}; int &x = v[0]; runs(3, [&] { v.clear(); }); (void)x; } // expected-error {{'x' was taken from 'v' before the call to 'runs', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
template <class F> void nest(const F &f) { once(f); }
template <class F> void nest2(const F &f) { runs(2, f); }
template <class F> void nest3(F &&f) { std::forward<F>(f)(); }
template <class F> void either(bool c, const F &f) { if (c) f(); else f(); }
void c1() { V v{1}; int &x = v[0]; nest([&] { v.push_back(x); }); }
void c2() { V v{1}; int &x = v[0]; nest2([&] { v.push_back(x); }); } // expected-error {{'x' was taken from 'v', which the lambda changes each time that 'nest2' calls it [weavec-safe:stale-borrow]}}
void c3() { V v{1}; int &x = v[0]; nest3([&] { v.push_back(x); }); }
void c4() { V v{1}; int &x = v[0]; auto f = [&] { v.push_back(x); }; runs(3, f); } // expected-error {{'x' was taken from 'v', which the lambda changes each time that 'runs' calls it [weavec-safe:stale-borrow]}}
void c5() { V v{1}; runs(3, [&v, &x = v[0]] { v.push_back(x); }); } // expected-error {{'x' was taken from 'v', which the lambda changes each time that 'runs' calls it [weavec-safe:stale-borrow]}}
void c6() { V v{1}; runs(3, [&v, p = &v[0]] { v.push_back(*p); }); } // expected-error {{'p' was taken from 'v', which the lambda changes each time that 'runs' calls it [weavec-safe:stale-borrow]}}
void c7() { V v{1}; runs(3, [&v, x = v[0]] { v.push_back(x); }); }
void c8() { V v{1}; int &x = v[0]; const std::function<void()> f = [&] { v.push_back(x); }; runs(3, f); } // expected-error {{'x' was taken from 'v', which the lambda changes each time that 'runs' calls it [weavec-safe:stale-borrow]}}
void c9(std::vector<std::string> &names) { V v; std::ranges::for_each(names, [&](const std::string &s) { v.push_back((int)s.size()); }); }
void d1() { V v{1}, w; int &x = v[0]; std::erase_if(w, [&](int i) { v.push_back(x); return i > 0; }); } // expected-error {{'x' was taken from 'v', which the lambda changes each time that 'erase_if' calls it [weavec-safe:stale-borrow]}}
void d2() { V v{1}, w; auto it = v.begin(); std::ranges::for_each(w, [&](int i) { *it++ = i; }); }
struct T { V items; void go() { int &x = items[0]; runs(3, [this, &x] { items.push_back(x); }); } }; // expected-error {{'x' was taken from 'items', which the lambda changes each time that 'runs' calls it [weavec-safe:stale-borrow]}}
void d3() { V v{1}; V *p = &v; runs(3, [p] { p->push_back(1); }); }
void d4() { std::vector<V> v{{1}}; V &x = v.back(); runs(3, [&] { x.push_back(1); }); }
void d5(std::vector<std::string> &out) { std::string &last = out.back(); runi(3, [&](int i) { last += "x"; out[0] = "y"; }); }
void d6(std::string text) { std::string_view rest = text; runs(3, [&] { rest.remove_prefix(1); }); }
void d7() { std::string buf; std::string_view v; runs(3, [&] { buf += "a"; v = buf; }); }
namespace n {
using V = std::vector<int>;
template <class F> void run2(const F &f) { f(); f(); }
template <class F> void run1(const F &f) { f(); }
template <class F, class G> void seq(const F &f, const G &g) { f(); g(); f(); }
void a1() { V v{1}; int &x = v[0]; run2([&v, &x] { v.push_back(x); }); } // expected-error {{'x' was taken from 'v', which the lambda changes each time that 'run2' calls it [weavec-safe:stale-borrow]}}
void a2() { V v{1}; int &x = v[0]; run1([&v, &x] { v.push_back(x); }); }
void a3() { V v{1}; int &x = v[0]; seq([&x] { ++x; }, [&v] { v.push_back(1); }); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
void a4() { V v{1}; int &x = v[0]; auto f = [&v, &x] { v.push_back(x); }; f(); f(); } // expected-error {{'f' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
void a5() { V v{1}; int &x = v[0]; auto f = [&v, &x] { v.push_back(x); }; seq(f, f); } // expected-error {{'x' was taken from 'v', which the lambda changes each time that 'seq' calls it [weavec-safe:stale-borrow]}} // expected-error {{'f' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void a6() { V v{1}; int &x = v[0]; for (int i = 0; i < 2; ++i) run1([&v, &x] { v.push_back(x); }); } // expected-error {{'x' was taken from 'v' before the call to 'run1', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
void a7() { V v; run2([&v] { v.push_back(1); }); }
}
namespace m {
void b2() { V v{1}; int *p = &v[0]; auto f = [&](int i) { v.push_back(i); p = &v[0]; }; f(1); f(2); }
void b3() { V v{1}; int *p = &v[0]; auto f = [&](int i) { v.push_back(*p); p = &v[0]; }; f(1); f(2); }
void d7() { std::string buf; std::string_view v; auto f = [&] { buf += "a"; v = buf; }; f(); f(); }
void d8() { std::string buf; std::string_view v; auto f = [&] { buf += "a"; v = buf; }; f(); f(); (void)v.size(); }
}
