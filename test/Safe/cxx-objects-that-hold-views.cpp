// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 206: what the views in an object that a function is
// given, or is called on, point into is apart from what else it is given.
#include <algorithm>
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
using SV = std::string_view;
namespace a {
struct F { SV x; int operator()(std::string &u) const { u.clear(); return (int)x.size(); } int go(std::string &u) const { u.clear(); return (int)x.size(); } int gu(std::string &u); };
int a(std::string &t) { F f{t}; return f.go(t); } // expected-error {{what 'f' holds points into 't', which 'go' may change [weavec-safe:call-alias]}}
int b(std::string &t) { F f{t}; return f(t); } // expected-error {{what 'f' holds points into 't', which 'operator()' may change [weavec-safe:call-alias]}}
int c(std::string &t) { F f{t}; return f.operator()(t); } // expected-error {{what 'f' holds points into 't', which 'operator()' may change [weavec-safe:call-alias]}}
int d(std::string &t) { return F{t}.go(t); } // expected-error {{what 'F{t}' holds points into 't', which 'go' may change [weavec-safe:call-alias]}}
int e(std::string &t) { return F{t}(t); } // expected-error {{what 'F{t}' holds points into 't', which 'operator()' may change [weavec-safe:call-alias]}}
int f(std::string &t) { F f{t}; return f.gu(t); } // expected-error {{what 'f' holds points into 't', which 'gu' may change [weavec-safe:call-alias]}}
int g(std::string &t) { F f{t}; f.gu(t); return 0; } // expected-error {{what 'f' holds points into 't', which 'gu' may change [weavec-safe:call-alias]}}
int h() { std::string t; F f{t}; return f(t); } // expected-error {{what 'f' holds points into 't', which 'operator()' may change [weavec-safe:call-alias]}}
int i() { std::string t; F f{t}; return f.go(t); } // expected-error {{what 'f' holds points into 't', which 'go' may change [weavec-safe:call-alias]}}
struct H { SV x; void operator()(std::string &u) const { u += x; } };
void j(std::string &t) { H f{t}; f(t); }
}
namespace b {
struct F { SV x; int go(std::string &u) const; void st(SV); int own(); };
int f1(F &f, std::string &u);
int f2(const F &f, std::string &u);
int f3(F f, std::string &u);
int f4(std::vector<SV> &f, std::string &u);
int f5(const std::vector<SV> &f, std::string &u);
int f6(std::optional<SV> &f, std::string &u);
int f7(SV &f, std::string &u);
int f8(const SV &f, std::string &u);
int f9(const F *f, std::string &u);
int f10(std::vector<F> &f, std::string &u);
int f11(const std::map<SV, int> &f, std::string &u);
int f12(const std::pair<SV, int> &f, std::string &u);
int f13(std::vector<SV> f, std::string &u);
int f14(std::span<const SV> f, std::string &u);
int f15(const F &f, std::vector<std::string> &u);
struct Sink { std::string all; void put(const F &f); void put2(SV s); void put3(const std::vector<SV> &s); };
int a1(std::string &t) { F f{t}; return f1(f, t); } // expected-error {{'f' points into 't', which 'f1' may change [weavec-safe:call-alias]}}
int a2(std::string &t) { F f{t}; return f2(f, t); } // expected-error {{'f' points into 't', which 'f2' may change [weavec-safe:call-alias]}}
int a3(std::string &t) { F f{t}; return f3(f, t); } // expected-error {{'f' points into 't', which 'f3' may change [weavec-safe:call-alias]}}
int a4(std::string &t) { std::vector<SV> f{t}; return f4(f, t); } // expected-error {{what 'f' holds points into 't', which 'f4' may change [weavec-safe:call-alias]}}
int a5(std::string &t) { std::vector<SV> f{t}; return f5(f, t); } // expected-error {{what 'f' holds points into 't', which 'f5' may change [weavec-safe:call-alias]}}
int a6(std::string &t) { std::optional<SV> f{t}; return f6(f, t); } // expected-error {{'f' points into 't', which 'f6' may change [weavec-safe:call-alias]}}
int a7(std::string &t) { SV f{t}; return f7(f, t); } // expected-error {{'f' points into 't', which 'f7' may change [weavec-safe:call-alias]}}
int a8(std::string &t) { SV f{t}; return f8(f, t); } // expected-error {{'f' points into 't', which 'f8' may change [weavec-safe:call-alias]}}
int a9(std::string &t) { F f{t}; return f9(&f, t); } // expected-error {{what '&f' holds points into 't', which 'f9' may change [weavec-safe:call-alias]}}
int a10(std::string &t) { std::vector<F> f{{t}}; return f10(f, t); } // expected-error {{what 'f' holds points into 't', which 'f10' may change [weavec-safe:call-alias]}}
int a11(std::string &t) { std::map<SV, int> f{{t, 1}}; return f11(f, t); } // expected-error {{what 'f' holds points into 't', which 'f11' may change [weavec-safe:call-alias]}}
int a12(std::string &t) { std::pair<SV, int> f{t, 1}; return f12(f, t); } // expected-error {{'f' points into 't', which 'f12' may change [weavec-safe:call-alias]}}
int a13(std::string &t) { std::vector<SV> f{t}; return f13(f, t); } // expected-error {{'f' points into 't', which 'f13' may change [weavec-safe:call-alias]}}
int a14(std::string &t) { std::vector<SV> f{t}; return f14(f, t); } // expected-error {{'f' points into 't', which 'f14' may change [weavec-safe:call-alias]}}
int a15(std::vector<std::string> &t) { F f{t[0]}; return f15(f, t); } // expected-error {{'f' points into 't', which 'f15' may change [weavec-safe:call-alias]}}
int a16(std::string &t) { return f2(F{t}, t); } // expected-error {{'F{t}' points into 't', which 'f2' may change [weavec-safe:call-alias]}}
void a17(Sink &s) { s.put2(s.all); } // expected-error {{'s.all' points into 's', which 'put2' may change [weavec-safe:call-alias]}}
void a18(Sink &s) { s.put(F{s.all}); } // expected-error {{'F{s.all}' points into 's', which 'put' may change [weavec-safe:call-alias]}}
void a19(Sink &s) { F f{s.all}; s.put(f); } // expected-error {{'f' points into 's', which 'put' may change [weavec-safe:call-alias]}}
void a20(Sink &s) { s.put3({s.all}); } // expected-error {{what '{s.all}' holds points into 's', which 'put3' may change [weavec-safe:call-alias]}}
int a21(std::string &t) { F f{t}; return f.go(t); } // expected-error {{what 'f' holds points into 't', which 'go' may change [weavec-safe:call-alias]}}
int a22(std::string &t, std::string &o) { F f{t}; return f2(f, o); }
}
namespace c {
struct Doc { std::string text; std::vector<SV> words; int n = 0; };
void count(const std::vector<SV> &w, std::string &out) { out += std::to_string(w.size()); }
void uses(const std::vector<SV> &w, std::string &out) { for (SV x : w) out += x; }
void size(const std::vector<SV> &w, std::string &t) { if (w.size() < t.size()) return; }
int a(std::string &t) { std::vector<SV> w{t}; count(w, t); return 0; }
int b(std::string &t) { std::vector<SV> w{t}; uses(w, t); return 0; } // expected-error {{what 'w' holds points into 't', which 'uses' may change [weavec-safe:call-alias]}}
int c(std::string &t) { std::vector<SV> w{t}; size(w, t); return (int)w[0].size(); }
int d(std::string &t, std::string &out) { std::vector<SV> w{t}; uses(w, out); return (int)w[0].size(); }
struct Tok { SV text; int kind; };
struct Parser { std::vector<Tok> toks; std::size_t at = 0; SV peek() { return toks[at].text; } bool parse(std::string &out) { out += peek(); return true; } };
int g(std::string &src, std::string &out) { Parser p; p.toks.push_back({src, 1}); return p.parse(out); }
int h(std::string &src) { Parser p; p.toks.push_back({src, 1}); return p.parse(src); }
struct Node { std::string name; std::vector<Node *> kids; };
void walk(std::vector<Node *> &stack, Node &root);
void keys(const std::map<SV, int> &m, std::map<std::string, int> &all);
int j(std::map<std::string, int> &all) { std::map<SV, int> m; for (auto &[k, v] : all) m[k] = v; keys(m, all); return 0; } // expected-error {{what 'm' holds points into 'all', which 'keys' may change [weavec-safe:call-alias]}}
struct Ctx { std::string &out; std::vector<SV> names; void emit(int &n); };
int k(std::string &o) { int n = 0; Ctx x{o, {}}; x.emit(n); return n; }
struct View { std::span<const int> s; int sum(std::vector<int> &scratch) const { scratch.clear(); int n = 0; for (int x : s) n += x; return n; } };
int l(std::vector<int> &v, std::vector<int> &w) { View x{v}; return x.sum(w); }
int m(std::vector<int> &v) { View x{v}; return x.sum(v); } // expected-error {{what 'x' holds points into 'v', which 'sum' may change [weavec-safe:call-alias]}}
int n(std::vector<int> &v) { View x{v}; auto y = x; return y.sum(v); } // expected-error {{what 'y' holds points into 'v', which 'sum' may change [weavec-safe:call-alias]}}
}
namespace d {
struct Tok { SV text; int n; };
void a0(const std::vector<SV> &w, std::string &t) { t.clear(); (void)w; }
void b0(const std::vector<SV> &w, std::string &t) { t.clear(); t += w[0]; }
void c0(const std::vector<SV> &w, std::string &t) { SV x = w[0]; t.clear(); t += x; }
void d0(const std::vector<SV> &w, std::string &t) { for (SV x : w) { t += "a"; t += x; } }
void e0(const std::vector<Tok> &w, std::string &t) { const Tok &x = w[0]; t.clear(); t += x.text; }
void f0(const std::vector<Tok> &w, std::string &t) { std::size_t n = w[0].text.size(); t.clear(); t += std::to_string(n); }
void g0(const std::vector<Tok> &w, std::string &t) { std::string copy(w[0].text); t.clear(); t += copy; }
void h0(const std::map<SV, int> &w, std::string &t) { const auto it = w.find("a"); t.clear(); if (it != w.end()) t += it->first; }
void i0(const std::vector<Tok> &w, std::string &t) { d0({w[0].text}, t); }
void j0(const std::vector<SV> &w, std::string &t) { const auto f = [&] { t.clear(); }; f(); t += w[0]; }
void a(std::string &t) { std::vector<SV> w{t}; a0(w, t); } // expected-error {{what 'w' holds points into 't', which 'a0' may change [weavec-safe:call-alias]}}
void b(std::string &t) { std::vector<SV> w{t}; b0(w, t); } // expected-error {{what 'w' holds points into 't', which 'b0' may change [weavec-safe:call-alias]}}
void c(std::string &t) { std::vector<SV> w{t}; c0(w, t); } // expected-error {{what 'w' holds points into 't', which 'c0' may change [weavec-safe:call-alias]}}
void d(std::string &t) { std::vector<SV> w{t}; d0(w, t); } // expected-error {{what 'w' holds points into 't', which 'd0' may change [weavec-safe:call-alias]}}
void e(std::string &t) { std::vector<Tok> w{{t, 1}}; e0(w, t); } // expected-error {{what 'w' holds points into 't', which 'e0' may change [weavec-safe:call-alias]}}
void f(std::string &t) { std::vector<Tok> w{{t, 1}}; f0(w, t); }
void g(std::string &t) { std::vector<Tok> w{{t, 1}}; g0(w, t); }
void h(std::string &t) { std::map<SV, int> w{{t, 1}}; h0(w, t); } // expected-error {{what 'w' holds points into 't', which 'h0' may change [weavec-safe:call-alias]}}
void i(std::string &t) { std::vector<Tok> w{{t, 1}}; i0(w, t); } // expected-error {{what 'w' holds points into 't', which 'i0' may change [weavec-safe:call-alias]}}
void j(std::string &t) { std::vector<SV> w{t}; j0(w, t); } // expected-error {{what 'w' holds points into 't', which 'j0' may change [weavec-safe:call-alias]}}
}
namespace e {
struct View { std::span<const int> s; int sum(std::vector<int> &scratch) const { scratch.clear(); int n = 0; for (int x : s) n += x; return n; } int two(std::vector<int> &v) const; };
int m(std::vector<int> &v) { View x{v}; return x.sum(v); } // expected-error {{what 'x' holds points into 'v', which 'sum' may change [weavec-safe:call-alias]}}
int n(std::vector<int> &v) { View x{v}; auto y = x; return y.sum(v); } // expected-error {{what 'y' holds points into 'v', which 'sum' may change [weavec-safe:call-alias]}}
int o(std::vector<int> &v) { View x{v}; View y(x); return y.two(v); } // expected-error {{what 'y' holds points into 'v', which 'two' may change [weavec-safe:call-alias]}}
int p(std::vector<int> &v) { View x{v}; View y{x.s}; return y.two(v); } // expected-error {{what 'y' holds points into 'v', which 'two' may change [weavec-safe:call-alias]}}
int q(std::vector<int> &v) { View x{v}; View y; y = x; return y.two(v); } // expected-error {{what 'y' holds points into 'v', which 'two' may change [weavec-safe:call-alias]}}
int r(std::vector<int> &v) { std::vector<View> all{{v}}; return all[0].two(v); } // expected-error {{what 'all[0]' holds points into 'v', which 'two' may change [weavec-safe:call-alias]}}
int s(std::vector<int> &v) { std::vector<View> all{{v}}; for (const View &x : all) x.two(v); return 0; } // expected-error {{the loop over 'all' continues after the call to 'two', which may change what 'v' owns [weavec-safe:stale-borrow]}} // expected-error {{'x' was taken from 'v' before the call to 'two', which may change what 'v' owns [weavec-safe:stale-borrow]}} // expected-error {{what 'x' holds points into 'v', which 'two' may change [weavec-safe:call-alias]}}
int t(std::vector<int> &v) { std::vector<View> all{{v}}; for (View x : all) x.two(v); return 0; } // expected-error {{the loop over 'all' continues after the call to 'two', which may change what 'v' owns [weavec-safe:stale-borrow]}} // expected-error {{what 'x' holds points into 'v', which 'two' may change [weavec-safe:call-alias]}}
int u(std::vector<int> &v) { View x{v}; const View &y = x; return y.two(v); } // expected-error {{what 'y' holds points into 'v', which 'two' may change [weavec-safe:call-alias]}}
int w(std::vector<int> &v) { View x{v}; const View *y = &x; return y->two(v); } // expected-error {{what 'y' holds points into 'v', which 'two' may change [weavec-safe:call-alias]}}
struct Q { View x; std::vector<int> &v; int go() { return x.two(v); } void set() { x.s = v; } }; // expected-error {{what 'this->x' holds points into 'v', which 'two' may change through 'this->v' [weavec-safe:call-alias]}}
}
namespace f {
int two(SV x, std::string &t) { t.clear(); return (int)x.size(); }
int a(std::string &t) { auto g = [x = SV(t)](std::string &u) { u.clear(); return x.size(); }; return (int)g(t); } // expected-error {{'g' points into 't', which 'operator()' may change [weavec-safe:call-alias]}}
int b(std::string &t) { std::function<int(std::string &)> g = [x = SV(t)](std::string &u) { u.clear(); return (int)x.size(); }; return g(t); } // expected-error {{what 'g' holds points into 't', which 'operator()' may change [weavec-safe:call-alias]}}
int c(std::string &t) { auto g = std::bind_front(two, SV(t)); return g(t); } // expected-error {{what 'g' holds points into 't', which 'operator()' may change [weavec-safe:call-alias]}}
int d(std::string &t) { auto g = std::bind(two, SV(t), std::placeholders::_1); return g(t); } // expected-error {{what 'g' holds points into 't', which 'operator()' may change [weavec-safe:call-alias]}}
struct F { SV x; int operator()(std::string &u) const { u.clear(); return (int)x.size(); } };
int e(std::string &t) { F f{t}; return f(t); } // expected-error {{what 'f' holds points into 't', which 'operator()' may change [weavec-safe:call-alias]}}
int f(std::string &t) { F f{t}; std::function<int(std::string &)> g = f; return g(t); } // expected-error {{what 'g' holds points into 't', which 'operator()' may change [weavec-safe:call-alias]}}
int g(std::string &t) { std::function<int(std::string &)> g = F{t}; return g(t); } // expected-error {{what 'g' holds points into 't', which 'operator()' may change [weavec-safe:call-alias]}}
struct N { std::span<int> x; std::vector<int> &v; int operator()() const { v.push_back(1); return x[0]; } };
int h(std::vector<int> &v) { std::function<int()> f = N{v, v}; return f(); } // expected-error {{'x' of 'N{v, v}' may point into 'v', which 'operator()' may change through its member 'v' [weavec-safe:call-alias]}}
int i(std::vector<int> &v) { N n{v, v}; std::function<int()> f(n); return f(); } // expected-error {{'x' of 'n' may point into 'v', which 'operator()' may change through its member 'v' [weavec-safe:call-alias]}}
int j(std::vector<int> &v) { N n{v, v}; auto f = n; return f(); } // expected-error {{'x' of 'f' may point into 'v', which 'operator()' may change through its member 'v' [weavec-safe:call-alias]}}
template <class G> int run(G g) { return g(); }
int k(std::vector<int> &v) { N n{v, v}; return run(n); } // expected-error {{'x' of 'n' may point into 'v', which 'run' may change through its member 'v' [weavec-safe:call-alias]}}
int l(std::vector<int> &v) { return run(N{v, v}); } // expected-error {{'x' of 'N{v, v}' may point into 'v', which 'run' may change through its member 'v' [weavec-safe:call-alias]}}
int m(std::vector<int> &v) { return run(std::function<int()>(N{v, v})); } // expected-error {{'x' of 'N{v, v}' may point into 'v', which 'operator()' may change through its member 'v' [weavec-safe:call-alias]}}
int run2(const std::function<int()> &g) { return g(); }
int n(std::vector<int> &v) { return run2(N{v, v}); } // expected-error {{'x' of 'N{v, v}' may point into 'v', which 'operator()' may change through its member 'v' [weavec-safe:call-alias]}}
int o(std::vector<int> &v) { std::vector<N> all; all.push_back(N{v, v}); return all[0](); } // expected-error {{'x' of 'N{v, v}' may point into 'v', which 'operator()' may change through its member 'v' [weavec-safe:call-alias]}} // expected-error {{'all' points into 'v', which the call to 'push_back' may reach through 'N{v, v}' [weavec-safe:stale-borrow]}} // expected-error {{'x' of 'all[0]' may point into 'v', which 'operator()' may change through its member 'v' [weavec-safe:call-alias]}}
int p(std::vector<int> &v) { std::vector<std::function<int()>> all; all.push_back(N{v, v}); return all[0](); } // expected-error {{'x' of 'N{v, v}' may point into 'v', which 'operator()' may change through its member 'v' [weavec-safe:call-alias]}}
int q(std::string &t, std::string &o) { auto g = std::bind_front(two, SV(t)); return g(o); }
int r(std::string &t, std::string &o) { F f{t}; std::function<int(std::string &)> g = f; return g(o); }
int s(std::vector<int> &v, std::vector<int> &w) { N n{v, w}; std::function<int()> f = n; return f(); }
int u(std::vector<int> &v) { auto n = [x = std::span(v), &v] { v.push_back(1); return x[0]; }; std::function<int()> f = n; return f(); } // expected-error {{'x' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int w(std::vector<int> &v) { return run2([x = std::span(v), &v] { v.push_back(1); return x[0]; }); } // expected-error {{'x' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
