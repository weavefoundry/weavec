// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 220: what a 'std::function' holds, or a pointer to a
// function points to, may keep a callable that it is given by value, alone or in
// an object.
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
namespace w129 {
using Fn = std::function<void()>;
struct Doc { std::vector<Fn> ls; };
struct Sink { std::vector<Fn> ls; };
static void erased(const std::function<void(Doc)> &f) { int n = 0; Doc d; d.ls.push_back([&n] { ++n; }); f(d); } // expected-error {{a borrow of 'n' is stored in what 'f' calls, which outlives it [weavec-safe:escape]}}
static void caller2(Sink &s) { erased([&s](Doc d) { s.ls.push_back(std::move(d.ls[0])); }); }
struct V { virtual ~V() = default; virtual void go(Doc d) = 0; };
struct K : V { Sink s; void go(Doc d) override { s.ls = std::move(d.ls); } };
static void v(V &x) { int n = 0; Doc d; d.ls.push_back([&n] { ++n; }); x.go(d); } // expected-error {{a borrow of 'n' is stored in what 'go' keeps, which outlives it [weavec-safe:escape]}}
static void v2(V &x) { Doc d; d.ls.push_back([] { }); x.go(d); x.go({}); }
} // namespace w129
namespace w130 {
using Fn = std::function<void()>;
struct Doc { std::vector<Fn> ls; };
#define P int n = 0; Doc d; d.ls.push_back([&n] { ++n; });
static void a(const std::function<void(Fn)> &f) { int n = 0; Fn g = [&n] { ++n; }; f(g); } // expected-error {{'g' is kept by what 'f' calls and captures 'n' by reference [weavec-safe:escape]}}
static void b(void (*f)(Fn)) { int n = 0; Fn g = [&n] { ++n; }; f(g); } // expected-error {{'g' is kept by what the function it is given to keeps and captures 'n' by reference [weavec-safe:escape]}}
static void c(const std::function<void(Doc)> &f) { P f(d); } // expected-error {{a borrow of 'n' is stored in what 'f' calls, which outlives it [weavec-safe:escape]}}
static void d(void (*f)(Doc)) { P f(d); } // expected-error {{a borrow of 'n' is stored in what the function it is given to keeps, which outlives it [weavec-safe:escape]}}
static void e(const std::function<void(const Doc &)> &f) { P f(d); }
static void f(void (*f)(const Doc &)) { P f(d); }
static void g(const std::function<void(const Fn &)> &f) { int n = 0; Fn g = [&n] { ++n; }; f(g); }
static void h(const std::function<void(Doc)> &f) { Doc d; d.ls.push_back([] {}); f(d); f({}); }
static void i(const std::function<void(Doc)> &f, const Doc &d) { f(d); }
static void j(const std::function<void(Doc &)> &f, Doc &d) { f(d); }
static void k(const std::function<void(Doc)> &f, Doc d) { f(std::move(d)); }
struct O { void (*p)(Doc); std::function<void(Doc)> q; };
static void l(const O &o) { P o.p(d); } // expected-error {{a borrow of 'n' is stored in what the function it is given to keeps, which outlives it [weavec-safe:escape]}}
static void m(const O &o) { P o.q(d); } // expected-error {{a borrow of 'n' is stored in what 'o.q' calls, which outlives it [weavec-safe:escape]}}
static void u(const O &o) { P auto z = [&](Doc e) { e.ls[0](); }; z(d); }
static void z1() { std::vector<Fn> kept; std::function<void(Fn)> post = [&](Fn g) { kept.push_back(std::move(g)); }; int n = 0; post([&n] { ++n; }); }
static void z7() { std::vector<Fn> kept; std::function<void(Fn)> post = [&](Fn g) { kept.push_back(std::move(g)); }; { int n = 0; post([&n] { ++n; }); } kept[0](); } // expected-error {{'kept' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
static void z8() { std::vector<Fn> kept; std::function<void(Doc)> post = [&](Doc g) { kept = std::move(g.ls); }; { P post(d); } kept[0](); } // expected-error {{a borrow of 'n' is stored in what the lambda keeps, which outlives it [weavec-safe:escape]}}
static void z9() { std::vector<Fn> kept; std::function<void(Fn)> post; bool b = true; if (b) post = [&](Fn g) { kept.push_back(std::move(g)); }; else post = [](Fn) {}; { int n = 0; post([&n] { ++n; }); } kept[0](); } // expected-error {{the lambda is kept by what 'post' calls and captures 'n' by reference [weavec-safe:escape]}} // expected-error {{'kept' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
static void z2() { int n = 0; std::vector<Fn> kept; std::function<void(Fn)> post = [&](Fn g) { kept.push_back(std::move(g)); }; post([&n] { ++n; }); kept[0](); }
static void z3() { int n = 0; std::vector<Fn> kept; auto post = [&](Fn g) { kept.push_back(std::move(g)); }; post([&n] { ++n; }); kept[0](); }
static void z4(const std::function<void(Fn)> &post) { auto n = std::make_shared<int>(); post([n] { }); }
static void z5() { int n = 0; std::function<void(Fn)> run = [](Fn g) { g(); }; run([&n] { ++n; }); }
static void z6() { int n = 0; auto run = [](Fn g) { g(); }; run([&n] { ++n; }); }
struct Q { std::function<void(Fn)> post; int n = 0; void go() { post([this] { ++n; }); } void ok() { post([] {}); } }; // expected-error {{the lambda is kept by what 'post' calls and captures 'this' [weavec-safe:escape]}}
} // namespace w130
namespace w137 {
using SV = std::string_view;
void q(std::string &t, const std::function<void(const std::function<std::size_t()> &)> &w) { auto f = [x = SV(t), &t] { auto n = x.size(); t.clear(); return n; }; w(f); } // expected-error {{'x' was taken from 't', which the lambda changes each time that 'operator()' calls it [weavec-safe:stale-borrow]}}
void q2(std::string &t, const std::function<void(std::function<std::size_t()>)> &w) { auto f = [x = SV(t), &t] { auto n = x.size(); t.clear(); return n; }; w(f); } // expected-error {{'f' is kept by what 'w' calls and captures 'x', which holds a borrow [weavec-safe:escape]}}
} // namespace w137
