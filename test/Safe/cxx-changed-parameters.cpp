// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 214: which of its parameters' objects a function changes,
// by its body, however it names them; and the characters of a string that the
// call cannot reach.
#include <algorithm>
#include <functional>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
namespace w102 {
struct N { std::vector<int> v; std::vector<N> k; std::vector<std::unique_ptr<N>> o; int n = 0; void grow() { v.push_back(1); } N &operator+=(int x) { v.push_back(x); return *this; } N() = default; N(N &&) = default; N &operator=(N &&) = default; };
struct C { std::vector<int> &r; };
void drop(N &a, N &b) { b.v.clear(); a.n = 1; }
void sw(N &a, N &b) { std::swap(a, b); }
void sw_b(N &a, N &b) { int &r = b.v[0]; sw(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'sw', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void rf(N &a, N &b) { N &x = b; x.v.clear(); }
void rf_b(N &a, N &b) { int &r = b.v[0]; rf(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'rf', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void nx(N &a, N &b) { drop(a, b); }
void nx_b(N &a, N &b) { int &r = b.v[0]; nx(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'nx', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void lm(N &a, N &b) { auto f = [&] { b.v.clear(); }; f(); }
void lm_b(N &a, N &b) { int &r = b.v[0]; lm(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'lm', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void lm2(N &a, N &b) { auto f = [&](int) { b.v.clear(); }; std::vector<int> t{1}; std::for_each(t.begin(), t.end(), f); }
void lm2_b(N &a, N &b) { int &r = b.v[0]; lm2(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'lm2', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void fn(N &a, N &b) { std::function<void()> f = [&] { b.v.clear(); }; f(); }
void fn_b(N &a, N &b) { int &r = b.v[0]; fn(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'fn', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void pa(N *a, N *b) { a = b; a->v.clear(); }
void pa_b(N &a, N &b) { int &r = b.v[0]; pa(&a, &b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'pa', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void pc(N *a, N *b) { N *p = a->n ? a : b; p->v.clear(); } // expected-error {{'p->v' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
void pc_b(N &a, N &b) { int &r = b.v[0]; pc(&a, &b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'pc', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void rc(N &a, N &b) { N &p = a.n ? a : b; p.v.clear(); }
void rc_b(N &a, N &b) { int &r = b.v[0]; rc(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'rc', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void il(N &a, N &b) { for (N *p : {&a, &b}) p->v.clear(); }
void il_b(N &a, N &b) { int &r = b.v[0]; il(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'il', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void ar(N &a, N &b) { N *t[2] = {&a, &b}; t[1]->v.clear(); }
void ar_b(N &a, N &b) { int &r = b.v[0]; ar(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'ar', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void ve(N &a, N &b) { std::vector<N *> t{&a, &b}; for (N *p : t) p->v.clear(); }
void ve_b(N &a, N &b) { int &r = b.v[0]; ve(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 've', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void ct(N &a, N &b) { C c{b.v}; c.r.clear(); }
void ct_b(N &a, N &b) { int &r = b.v[0]; ct(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'ct', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void mv(N &a, N &b) { a = std::move(b); } // expected-error {{'b' is left moved when the function returns [weavec-safe:owner-moved]}}
void mv_b(N &a, N &b) { int &r = b.v[0]; mv(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'mv', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void mv2(N &a, N &b) { std::vector<int> t = std::move(b.v); a.n = (int)t.size(); } // expected-error {{'b.v' is left moved when the function returns [weavec-safe:owner-moved]}}
void mv2_b(N &a, N &b) { int &r = b.v[0]; mv2(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'mv2', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void ex(N &a, N &b) { a.v = std::exchange(b.v, {}); }
void ex_b(N &a, N &b) { int &r = b.v[0]; ex(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'ex', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void tp(N &a, N &b) { auto t = std::tie(a, b); std::get<1>(t).v.clear(); }
void tp_b(N &a, N &b) { int &r = b.v[0]; tp(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'tp', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void sb(N &a, N &b) { auto t = std::tie(a, b); auto &[x, y] = t; y.v.clear(); }
void sb_b(N &a, N &b) { int &r = b.v[0]; sb(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'sb', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void rw(N &a, N &b) { auto r = std::ref(b); r.get().v.clear(); }
void rw_b(N &a, N &b) { int &r = b.v[0]; rw(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'rw', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void sp(N &a, N &b) { std::span<int> s(b.v); s[0] = 1; b.v.push_back(2); }
void sp_b(N &a, N &b) { int &r = b.v[0]; sp(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'sp', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void bi(N &a, N &b) { auto o = std::back_inserter(b.v); *o = 1; }
void bi_b(N &a, N &b) { int &r = b.v[0]; bi(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'bi', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void al(N &a, N &b) { std::copy(a.v.begin(), a.v.end(), std::back_inserter(b.v)); }
void al_b(N &a, N &b) { int &r = b.v[0]; al(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'al', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void er(N &a, N &b) { std::erase(b.v, 1); }
void er_b(N &a, N &b) { int &r = b.v[0]; er(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'er', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void me(N &a, N &b) { b.grow(); }
void me_b(N &a, N &b) { int &r = b.v[0]; me(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'me', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void me2(N &a, N &b) { (b.*&N::grow)(); }
void me2_b(N &a, N &b) { int &r = b.v[0]; me2(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'me2', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void in(N &a, N &b) { std::invoke(&N::grow, b); }
void in_b(N &a, N &b) { int &r = b.v[0]; in(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'in', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void fp(N &a, N &b) { void (*q)(N &, N &) = drop; q(a, b); }
void fp_b(N &a, N &b) { int &r = b.v[0]; fp(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'fp', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void wh(N *a, N *b) { N *p = b; while (p) { p->v.clear(); p = nullptr; } }
void wh_b(N &a, N &b) { int &r = b.v[0]; wh(&a, &b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'wh', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void it(N &a, N &b) { auto i = b.v.begin(); b.v.erase(i); }
void it_b(N &a, N &b) { int &r = b.v[0]; it(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'it', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void kd(N &a, N &b) { for (N &k : b.k) k.v.clear(); }
void kd_b(N &a, N &b) { int &r = b.k[0].v[0]; kd(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'kd', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void kw(N &a, N &b) { for (N &k : b.k) k.grow(); }
void kw_b(N &a, N &b) { int &r = b.k[0].v[0]; kw(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'kw', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void kx(N &a, N &b) { for (auto &u : b.o) u->grow(); }
void kx_b(N &a, N &b) { int &r = b.o[0]->v[0]; kx(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'kx', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void ky(N &a, N &b) { b.o[0]->o.clear(); }
void ky_b(N &a, N &b) { int &r = b.o[0]->v[0]; ky(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'ky', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void kz(N &a, N &b) { auto &q = b.k; q.clear(); }
void kz_b(N &a, N &b) { int &r = b.k[0].n; kz(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'kz', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void op(N &a, N &b) { b += 1; }
void op_b(N &a, N &b) { int &r = b.v[0]; op(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'op', which may change what 'b' owns [weavec-safe:stale-borrow]}}
void st(N &a, N &b) { b = N(); }
void st_b(N &a, N &b) { int &r = b.v[0]; st(a, b); r = 1; } // expected-error {{'r' was taken from 'b' before the call to 'st', which may change what 'b' owns [weavec-safe:stale-borrow]}}
} // namespace w102
namespace w105 {
static int count; // expected-error {{every thread can reach the global 'count', and 'int' is not safe to share [weavec-safe:thread-share]}}
static void bump(int &n) { ++n; }
static void tick() { ++count; }
static void wipe(std::string &s) { s.clear(); }
struct S { std::string c; int n = 0; std::string *p;
  void a() { char &r = c[0]; tick(); r = 'x'; }
  void b() { char &r = c[0]; bump(n); r = 'x'; }
  void d() { char &r = c[0]; wipe(c); r = 'x'; } // expected-error {{'r' points at the characters of 'c', which the call to 'wipe' may have moved [weavec-safe:stale-borrow]}}
  void e() { char &r = c[0]; auto f = [this] { ++n; }; f(); r = 'x'; }
  void g() { char &r = c[0]; auto f = [this] { c.clear(); }; f(); r = 'x'; } // expected-error {{'r' was taken from 'c' before the call of 'f', which changes 'c' [weavec-safe:stale-borrow]}}
  void h() { char &r = c[0]; std::function<void()> f = [this] { c += 'x'; }; f(); r = 'x'; } // expected-error {{'r' was taken from 'c' before the call of 'f', which changes 'c' [weavec-safe:stale-borrow]}}
  void i() { char &r = c[0]; std::function<void()> f = [this] { ++n; }; f(); r = 'x'; }
  void j() { char &r = c[0]; auto f = [this] { wipe(c); }; f(); r = 'x'; } // expected-error {{'r' was taken from 'c' before the call of 'f', which changes 'c' [weavec-safe:stale-borrow]}}
};
void a(std::string &s, int &n) { char &r = s[0]; bump(n); r = 'x'; }
void b(std::string &s, int &n) { char &r = s[0]; wipe(s); r = 'x'; } // expected-error {{'r' points at the characters of 's', which the call to 'wipe' may have moved [weavec-safe:stale-borrow]}}
void c(std::string &s, int &n) { char &r = s[0]; auto f = [&] { ++n; }; f(); r = 'x'; }
void d(std::string &s, int &n) { char &r = s[0]; auto f = [&] { s.clear(); }; f(); r = 'x'; } // expected-error {{'r' was taken from 's' before the call of 'f', which changes 's' [weavec-safe:stale-borrow]}}
void e(std::string &s, int &n) { char &r = s[0]; auto f = [&s] { wipe(s); }; f(); r = 'x'; } // expected-error {{'r' was taken from 's' before the call of 'f', which changes 's' [weavec-safe:stale-borrow]}}
void f(std::string &s, int &n) { char &r = s[0]; std::function<void()> f = [&s] { wipe(s); }; f(); r = 'x'; } // expected-error {{'r' was taken from 's' before the call of 'f', which changes 's' [weavec-safe:stale-borrow]}}
void g(std::string &s, int &n) { std::string &q = s; char &r = s[0]; auto f = [&q] { wipe(q); }; f(); r = 'x'; } // expected-error {{'r' was taken from 's' before the call of 'f', which changes 's' [weavec-safe:stale-borrow]}}
void h(std::string &s, std::string &t) { char &r = s[0]; wipe(t); r = 'x'; } // expected-error {{'r' points at the characters of 's', which the call to 'wipe' may have moved [weavec-safe:stale-borrow]}}
void i(S &s, std::string &t) { char &r = t[0]; s.a(); r = 'x'; }
void j(S &s, std::string &t) { char &r = t[0]; s.d(); r = 'x'; }
void k(std::string *s, int &n) { char &r = (*s)[0]; std::string *q = s; auto f = [q] { wipe(*q); }; f(); r = 'x'; } // expected-error {{'r' was taken from 's' before the call of 'f', which changes 's' [weavec-safe:stale-borrow]}}
} // namespace w105
