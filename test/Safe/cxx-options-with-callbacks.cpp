// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 209: an object with callables that is given to a function
// of the program, by value, by reference or written in braces: the body of the
// function says whether it copies them, and where.
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace w40 {
struct Options { std::function<void(int)> onProgress; std::string name; int n = 3; };
class J1 { public: explicit J1(Options o) : o_(std::move(o)) {} void run() { for (int i = 0; i < o_.n; ++i) if (o_.onProgress) o_.onProgress(i); } private: Options o_; };
class J2 { public: explicit J2(const Options &o) : o_(o) {} void run() { for (int i = 0; i < o_.n; ++i) if (o_.onProgress) o_.onProgress(i); } private: Options o_; };
class J3 { public: explicit J3(const Options &o) : o_(o) {} void run() { for (int i = 0; i < o_.n; ++i) if (o_.onProgress) o_.onProgress(i); } private: const Options &o_; };
class J4 { public: J4() = default; void set(Options o) { o_ = std::move(o); } void run() { o_.onProgress(1); } private: Options o_; };
class J5 { public: J5() = default; void set(const Options &o) { o_ = o; } void run() { o_.onProgress(1); } private: Options o_; };
void go(const Options &o) { if (o.onProgress) o.onProgress(1); }
void go2(Options o) { if (o.onProgress) o.onProgress(1); }
int a() { int seen = 0; Options o; o.onProgress = [&](int i) { seen = i; }; J1 j(o); j.run(); return seen; }
int b() { int seen = 0; Options o; o.onProgress = [&](int i) { seen = i; }; J2 j(o); j.run(); return seen; }
int c() { int seen = 0; Options o; o.onProgress = [&](int i) { seen = i; }; J3 j(o); j.run(); return seen; }
int d() { int seen = 0; Options o{[&](int i) { seen = i; }, "x", 2}; J1 j(std::move(o)); j.run(); return seen; }
int e() { int seen = 0; J1 j({[&](int i) { seen = i; }, "x", 2}); j.run(); return seen; }
int f() { int seen = 0; J2 j({[&](int i) { seen = i; }, "x", 2}); j.run(); return seen; }
int g() { int seen = 0; Options o{[&](int i) { seen = i; }, "x", 2}; J4 j; j.set(o); j.run(); return seen; }
int h() { int seen = 0; Options o{[&](int i) { seen = i; }, "x", 2}; J5 j; j.set(o); j.run(); return seen; }
int i() { int seen = 0; Options o{[&](int i) { seen = i; }, "x", 2}; go(o); go2(o); return seen; }
int k() { int seen = 0; Options o{[&](int i) { seen = i; }, "x", 2}; auto j = std::make_unique<J1>(o); j->run(); return seen; }
int l() { int seen = 0; Options o{[&](int i) { seen = i; }, "x", 2}; auto j = std::make_unique<J2>(o); j->run(); return seen; }
int m() { int seen = 0; Options o{[&](int i) { seen = i; }, "x", 2}; std::vector<J1> v; v.emplace_back(o); v[0].run(); return seen; }
J1 B1() { int seen = 0; Options o{[&](int i) { seen = i; }, "x", 2}; J1 j(o); return j; } // expected-error {{'j' holds a borrow of 'seen' and is returned [weavec-safe:escape]}}
J2 B2() { int seen = 0; Options o{[&](int i) { seen = i; }, "x", 2}; J2 j(o); return j; } // expected-error {{'j' holds a borrow of 'seen' and is returned [weavec-safe:escape]}}
int B3() { J5 j; { int seen = 0; Options o{[&](int i) { seen = i; }, "x", 2}; j.set(o); } j.run(); return 0; } // expected-error {{'j' points into 'seen', whose lifetime has ended [weavec-safe:stale-borrow]}}
int B4() { J4 j; { int seen = 0; Options o{[&](int i) { seen = i; }, "x", 2}; j.set(o); } j.run(); return 0; } // expected-error {{'j' points into 'seen', whose lifetime has ended [weavec-safe:stale-borrow]}}
std::unique_ptr<J2> B5() { int seen = 0; Options o{[&](int i) { seen = i; }, "x", 2}; return std::make_unique<J2>(o); } // expected-error {{'std::make_unique<J2>(o)' holds a borrow of 'seen' and is returned [weavec-safe:escape]}}
void B6(J5 &j) { int seen = 0; Options o{[&](int i) { seen = i; }, "x", 2}; j.set(o); } // expected-error {{'o' holds a callable that uses 'seen', and 'set' may keep a copy of it [weavec-safe:escape]}}
int B7() { std::unique_ptr<J2> p; { int seen = 0; Options o{[&](int i) { seen = i; }, "x", 2}; p = std::make_unique<J2>(o); } p->run(); return 0; } // expected-error {{'p' points into 'seen', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
namespace w41 {
struct Options { std::function<void(int)> onProgress; std::string name; int n = 3; };
struct Sink { Options kept; std::vector<Options> all; std::function<void(int)> f; };
struct K1 { Options o_; explicit K1(Options o) : o_(std::move(o)) {} };
struct K2 { Options o_; explicit K2(const Options &o) : o_(o) {} };
struct K3 { std::function<void(int)> f_; explicit K3(Options o) : f_(std::move(o.onProgress)) {} };
struct K4 { int n; K4(Options o, Sink &s) : n(o.n) { s.kept = std::move(o); } };
struct Hub {
  std::vector<Options> all;
  std::map<std::string, std::function<void(int)>> named;
  void byRef(const Options &o) { all.push_back(o); }
  void name(const Options &o) { named[o.name] = o.onProgress; }
  void other(const Options &o, Hub &h) { h.all.push_back(o); }
  void both(const Options &o, Hub &h) { all.push_back(o); h.all.push_back(o); }
  void run() const { for (auto &o : all) o.onProgress(1); for (auto &[n, f] : named) f(2); }
};
void onlyRuns(Options o) { o.onProgress(1); }
void moves(Options o, Sink &s) { s.kept = std::move(o); }
void movesPart(Options o, Sink &s) { s.f = std::move(o.onProgress); }
void pushes(Options o, Sink &s) { s.all.push_back(o); }
void wraps(Options o, Sink &s) { s.f = [o](int i) { o.onProgress(i); }; }
void wraps2(Options o, Sink &s) { s.f = [f = std::move(o.onProgress)](int i) { f(i); }; }
void hands(Options o, Sink &s) { moves(std::move(o), s); }
void handsOn(Options o) { onlyRuns(std::move(o)); }
Options gives(Options o) { o.n++; return o; }
std::function<void(int)> part(Options o) { return std::move(o.onProgress); }
void unseen(Options o);
void a1() { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; onlyRuns(o); handsOn(o); }
void a2() { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; auto p = gives(o); p.onProgress(1); part(o)(1); }
void a3() { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; Hub h; h.byRef(o); h.name(o); h.run(); }
void a4() { int x = 0; onlyRuns({[&](int i) { x = i; }, "x", 2}); }
void a5() { int x = 0; K1 k({[&](int i) { x = i; }, "x", 2}); k.o_.onProgress(1); K2 l({[&](int i) { x = i; }, "x", 2}); K3 m({[&](int i) { x = i; }, "x", 2}); m.f_(1); }
void b1(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; moves(o, s); } // expected-error {{a borrow of 'x' is stored in what 'moves' keeps, which outlives it [weavec-safe:escape]}}
void b2(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; movesPart(o, s); } // expected-error {{a borrow of 'x' is stored in what 'movesPart' keeps, which outlives it [weavec-safe:escape]}}
void b3(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; pushes(o, s); } // expected-error {{a borrow of 'x' is stored in what 'pushes' keeps, which outlives it [weavec-safe:escape]}}
void b4(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; wraps(o, s); } // expected-error {{a borrow of 'x' is stored in what 'wraps' keeps, which outlives it [weavec-safe:escape]}}
void b5(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; wraps2(o, s); } // expected-error {{a borrow of 'x' is stored in what 'wraps2' keeps, which outlives it [weavec-safe:escape]}}
void b6(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; hands(o, s); } // expected-error {{a borrow of 'x' is stored in what 'hands' keeps, which outlives it [weavec-safe:escape]}}
Options b7() { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; return gives(o); } // expected-error {{'gives(o)' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
auto b8() { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; return part(o); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
void b9() { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; unseen(o); } // expected-error {{a borrow of 'x' is stored in what 'unseen' keeps, which outlives it [weavec-safe:escape]}}
void c1(Hub &h) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; Hub mine; mine.other(o, h); } // expected-error {{'o' holds a callable that uses 'x', and 'other' may keep a copy of it [weavec-safe:escape]}}
void c2(Hub &h) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; Hub mine; mine.both(o, h); } // expected-error {{'o' holds a callable that uses 'x', and 'both' may keep a copy of it [weavec-safe:escape]}}
void c3() { Hub h; { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; h.byRef(o); } h.run(); } // expected-error {{'h' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
void c4() { Hub h; { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; h.name(o); } h.run(); } // expected-error {{'h' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
Hub c5() { Hub h; O h.byRef(o); return h; } // expected-error {{unknown type name 'O'}} // expected-error {{expected ';' at end of declaration}}
void c6(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; K4 k(o, s); } // expected-error {{a borrow of 'x' is stored in what 'K4' keeps, which outlives it [weavec-safe:escape]}}
void c7(Sink &s) { int x = 0; K4 k({[&](int i) { x = i; }, "x", 2}, s); } // expected-error {{the lambda is kept by 'onProgress' and captures 'x' by reference [weavec-safe:escape]}}
K1 c8() { int x = 0; K1 k({[&](int i) { x = i; }, "x", 2}); return k; } // expected-error {{'k' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
K3 c9() { int x = 0; K3 k({[&](int i) { x = i; }, "x", 2}); return k; } // expected-error {{'k' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
void d1() { std::unique_ptr<K1> p; { int x = 0; K1 k({[&](int i) { x = i; }, "x", 2}); p = std::make_unique<K1>(k); } p->o_.onProgress(1); } // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
K2 d2() { int x = 0; return K2({[&](int i) { x = i; }, "x", 2}); } // expected-error {{the lambda is kept by 'onProgress' and captures 'x' by reference [weavec-safe:escape]}}
void d3(Sink &s) { int x = 0; moves({[&](int i) { x = i; }, "x", 2}, s); } // expected-error {{a borrow of 'x' is stored in what 'moves' keeps, which outlives it [weavec-safe:escape]}}
void d4() { Hub h; { int x = 0; h.byRef({[&](int i) { x = i; }, "x", 2}); } h.run(); } // expected-error {{'h' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
struct Has { Hub h_; void go() { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; h_.byRef(o); } void go2() { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; h_.run(); onlyRuns(o); } }; // expected-error {{'o' holds a callable that uses 'x', and 'byRef' may keep a copy of it [weavec-safe:escape]}}
struct Has2 { Hub h_; void go() { h_.byRef({[this](int) { h_.all.clear(); }, "x", 2}); } }; // expected-error {{'{[this](int) { this->h_.all.clear(); ...' holds a callable that uses 'this object', and 'byRef' may keep a copy of it [weavec-safe:escape]}}
}
namespace w43 {
struct Options { std::function<void(int)> onProgress; std::string name; int n = 3; };
struct Sink { Options kept; std::vector<Options> all; std::function<void(int)> f; };
Options gives(const Options &o) { return o; }
Options gives2(const Options &o) { Options c = o; c.n++; return c; }
std::function<void(int)> part(const Options &o) { return o.onProgress; }
std::vector<Options> many(const Options &o) { return {o, o}; }
Options builds(const Options &o) { return {o.onProgress, "y", 1}; }
void wraps(const Options &o, Sink &s) { s.f = [f = o.onProgress](int i) { f(i); }; }
void wraps2(const Options &o, Sink &s) { auto f = o.onProgress; s.f = [f](int i) { f(i); }; }
void wraps3(const Options &o, Sink &s) { s.f = [f = std::function<void(int)>(o.onProgress)](int i) { f(i); }; }
void a2() { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; auto p = gives(o); p.onProgress(1); part(o)(1); for (auto &q : many(o)) q.onProgress(2); builds(o).onProgress(1); }
Options b1() { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; return gives(o); } // expected-error {{'gives(o)' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
Options b2() { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; return gives2(o); } // expected-error {{'gives2(o)' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
auto b3() { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; return part(o); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
auto b4() { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; return many(o); } // expected-error {{'many(o)' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
auto b5() { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; return builds(o); } // expected-error {{'builds(o)' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
auto b6() { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; auto p = gives(o); return p; } // expected-error {{'p' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
void b7(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; auto p = gives(o); s.all.push_back(p); } // expected-error {{a borrow of 'x' is stored in 's.all', which outlives it [weavec-safe:escape]}}
void c1(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; wraps(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'wraps' may keep a copy of it [weavec-safe:escape]}}
void c2(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; wraps2(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'wraps2' may keep a copy of it [weavec-safe:escape]}}
void c3(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; wraps3(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'wraps3' may keep a copy of it [weavec-safe:escape]}}
}
namespace w45 {
struct Options { std::function<void(int)> onProgress; std::string name; int n = 3; };
struct Sink { Options kept; std::vector<Options> all; std::function<void(int)> f; std::map<int, std::function<void(int)>> by; std::optional<Options> maybe; std::unique_ptr<Options> own; };
void d1(const Options &o, Sink &s) { auto f = o.onProgress; s.f = f; }
void d2(const Options &o, Sink &s) { auto f = o.onProgress; s.f = std::move(f); }
void d3(const Options &o, Sink &s) { Options c = o; s.kept = c; }
void d4(const Options &o, Sink &s) { Options c; c.onProgress = o.onProgress; s.kept = std::move(c); }
void d5(const Options &o, Sink &s) { Options c{o.onProgress, "x", 1}; s.all.push_back(c); }
void d6(const Options &o, Sink &s) { s.all.push_back({o.onProgress, "x", 1}); }
void d7(const Options &o, Sink &s) { s.by[1] = o.onProgress; }
void d8(const Options &o, Sink &s) { s.by.emplace(1, o.onProgress); }
void d9(const Options &o, Sink &s) { s.maybe = o; }
void e1(const Options &o, Sink &s) { s.own = std::make_unique<Options>(o); }
void e2(const Options &o, Sink &s) { s.f = std::bind_front(o.onProgress); }
void e3(const std::vector<Options> &v, Sink &s) { for (const Options &o : v) s.all.push_back(o); }
void e4(const std::vector<Options> &v, Sink &s) { for (const Options &o : v) { auto f = o.onProgress; s.by[1] = f; } }
void e5(const std::vector<Options> &v, Sink &s) { s.f = v[0].onProgress; }
void e6(const std::vector<Options> &v, Sink &s) { s.f = [v](int i) { v[0].onProgress(i); }; }
void e7(const std::vector<Options> &v, Sink &s) { s.f = [f = v.at(0).onProgress](int i) { f(i); }; }
void e8(const Options &o, Sink &s) { const auto &[f, name, n] = o; s.f = f; }
void e9(const Options &o, Sink &s) { std::vector<std::function<void(int)>> fs; fs.push_back(o.onProgress); s.f = fs[0]; }
void f1(const Options &o, Sink &s) { auto run = [&] { s.f = o.onProgress; }; run(); }
void f2(const Options &o, Sink &s) { std::function<void(int)> f = o.name.empty() ? s.f : o.onProgress; s.f = f; }
void f3(const Options &o, Sink &s) { const auto &f = o.onProgress; s.f = f; }
void f4(const Options &o, Sink &s) { const Options *p = &o; s.f = p->onProgress; }
void f5(const Options &o, Sink &s) { s.f = [o](int i) { o.onProgress(i); }; }
void b1(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d1(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'd1' may keep a copy of it [weavec-safe:escape]}}
void b2(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d2(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'd2' may keep a copy of it [weavec-safe:escape]}}
void b3(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d3(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'd3' may keep a copy of it [weavec-safe:escape]}}
void b4(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d4(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'd4' may keep a copy of it [weavec-safe:escape]}}
void b5(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d5(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'd5' may keep a copy of it [weavec-safe:escape]}}
void b6(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d6(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'd6' may keep a copy of it [weavec-safe:escape]}}
void b7(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d7(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'd7' may keep a copy of it [weavec-safe:escape]}}
void b8(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d8(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'd8' may keep a copy of it [weavec-safe:escape]}}
void b9(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d9(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'd9' may keep a copy of it [weavec-safe:escape]}}
void c1(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; e1(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'e1' may keep a copy of it [weavec-safe:escape]}}
void c2(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; e2(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'e2' may keep a copy of it [weavec-safe:escape]}}
void c3(Sink &s) { int x = 0; std::vector<Options> v; v.push_back({[&](int i) { x = i; }, "x", 2}); e3(v, s); } // expected-error {{'v' holds a callable that uses 'x', and 'e3' may keep a copy of it [weavec-safe:escape]}}
void c4(Sink &s) { int x = 0; std::vector<Options> v; v.push_back({[&](int i) { x = i; }, "x", 2}); e4(v, s); } // expected-error {{'v' holds a callable that uses 'x', and 'e4' may keep a copy of it [weavec-safe:escape]}}
void c5(Sink &s) { int x = 0; std::vector<Options> v; v.push_back({[&](int i) { x = i; }, "x", 2}); e5(v, s); } // expected-error {{'v' holds a callable that uses 'x', and 'e5' may keep a copy of it [weavec-safe:escape]}}
void c6(Sink &s) { int x = 0; std::vector<Options> v; v.push_back({[&](int i) { x = i; }, "x", 2}); e6(v, s); } // expected-error {{'v' holds a callable that uses 'x', and 'e6' may keep a copy of it [weavec-safe:escape]}}
void c7(Sink &s) { int x = 0; std::vector<Options> v; v.push_back({[&](int i) { x = i; }, "x", 2}); e7(v, s); } // expected-error {{'v' holds a callable that uses 'x', and 'e7' may keep a copy of it [weavec-safe:escape]}}
void c8(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; e8(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'e8' may keep a copy of it [weavec-safe:escape]}}
void c9(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; e9(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'e9' may keep a copy of it [weavec-safe:escape]}}
void g1(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; f1(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'f1' may keep a copy of it [weavec-safe:escape]}}
void g2(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; f2(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'f2' may keep a copy of it [weavec-safe:escape]}}
void g3(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; f3(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'f3' may keep a copy of it [weavec-safe:escape]}}
void g4(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; f4(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'f4' may keep a copy of it [weavec-safe:escape]}}
void g5(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; f5(o, s); } // expected-error {{'o' holds a callable that uses 'x', and 'f5' may keep a copy of it [weavec-safe:escape]}}
}
namespace w46 {
struct Options { std::function<void(int)> onProgress; std::string name; int n = 3; };
struct Sink { Options kept; std::vector<Options> all; std::function<void(int)> f; std::map<int, std::function<void(int)>> by; std::optional<Options> maybe; std::unique_ptr<Options> own; };
void d1(Options o, Sink &s) { auto f = o.onProgress; s.f = f; }
void d2(Options o, Sink &s) { auto f = o.onProgress; s.f = std::move(f); }
void d3(Options o, Sink &s) { Options c = o; s.kept = c; }
void d4(Options o, Sink &s) { Options c; c.onProgress = o.onProgress; s.kept = std::move(c); }
void d5(Options o, Sink &s) { Options c{o.onProgress, "x", 1}; s.all.push_back(c); }
void d6(Options o, Sink &s) { s.all.push_back({o.onProgress, "x", 1}); }
void d7(Options o, Sink &s) { s.by[1] = o.onProgress; }
void d8(Options o, Sink &s) { s.by.emplace(1, o.onProgress); }
void d9(Options o, Sink &s) { s.maybe = o; }
void e1(Options o, Sink &s) { s.own = std::make_unique<Options>(o); }
void e2(Options o, Sink &s) { s.f = std::bind_front(o.onProgress); }
void e3(std::vector<Options> v, Sink &s) { for (const Options &o : v) s.all.push_back(o); }
void e4(std::vector<Options> v, Sink &s) { for (const Options &o : v) { auto f = o.onProgress; s.by[1] = f; } }
void e5(std::vector<Options> v, Sink &s) { s.f = v[0].onProgress; }
void e6(std::vector<Options> v, Sink &s) { s.f = [v](int i) { v[0].onProgress(i); }; }
void e7(std::vector<Options> v, Sink &s) { s.f = [f = v.at(0).onProgress](int i) { f(i); }; }
void e8(Options o, Sink &s) { const auto &[f, name, n] = o; s.f = f; }
void e9(Options o, Sink &s) { std::vector<std::function<void(int)>> fs; fs.push_back(o.onProgress); s.f = fs[0]; }
void f1(Options o, Sink &s) { auto run = [&] { s.f = o.onProgress; }; run(); }
void f2(Options o, Sink &s) { std::function<void(int)> f = o.name.empty() ? s.f : o.onProgress; s.f = f; }
void f3(Options o, Sink &s) { const auto &f = o.onProgress; s.f = f; }
void f4(Options o, Sink &s) { const Options *p = &o; s.f = p->onProgress; }
void f5(Options o, Sink &s) { s.f = [o](int i) { o.onProgress(i); }; }
void b1(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d1(o, s); } // expected-error {{a borrow of 'x' is stored in what 'd1' keeps, which outlives it [weavec-safe:escape]}}
void b2(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d2(o, s); } // expected-error {{a borrow of 'x' is stored in what 'd2' keeps, which outlives it [weavec-safe:escape]}}
void b3(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d3(o, s); } // expected-error {{a borrow of 'x' is stored in what 'd3' keeps, which outlives it [weavec-safe:escape]}}
void b4(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d4(o, s); } // expected-error {{a borrow of 'x' is stored in what 'd4' keeps, which outlives it [weavec-safe:escape]}}
void b5(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d5(o, s); } // expected-error {{a borrow of 'x' is stored in what 'd5' keeps, which outlives it [weavec-safe:escape]}}
void b6(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d6(o, s); } // expected-error {{a borrow of 'x' is stored in what 'd6' keeps, which outlives it [weavec-safe:escape]}}
void b7(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d7(o, s); } // expected-error {{a borrow of 'x' is stored in what 'd7' keeps, which outlives it [weavec-safe:escape]}}
void b8(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d8(o, s); } // expected-error {{a borrow of 'x' is stored in what 'd8' keeps, which outlives it [weavec-safe:escape]}}
void b9(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; d9(o, s); } // expected-error {{a borrow of 'x' is stored in what 'd9' keeps, which outlives it [weavec-safe:escape]}}
void c1(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; e1(o, s); } // expected-error {{a borrow of 'x' is stored in what 'e1' keeps, which outlives it [weavec-safe:escape]}}
void c2(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; e2(o, s); } // expected-error {{a borrow of 'x' is stored in what 'e2' keeps, which outlives it [weavec-safe:escape]}}
void c3(Sink &s) { int x = 0; std::vector<Options> v; v.push_back({[&](int i) { x = i; }, "x", 2}); e3(v, s); } // expected-error {{a borrow of 'x' is stored in what 'e3' keeps, which outlives it [weavec-safe:escape]}}
void c4(Sink &s) { int x = 0; std::vector<Options> v; v.push_back({[&](int i) { x = i; }, "x", 2}); e4(v, s); } // expected-error {{a borrow of 'x' is stored in what 'e4' keeps, which outlives it [weavec-safe:escape]}}
void c5(Sink &s) { int x = 0; std::vector<Options> v; v.push_back({[&](int i) { x = i; }, "x", 2}); e5(v, s); } // expected-error {{a borrow of 'x' is stored in what 'e5' keeps, which outlives it [weavec-safe:escape]}}
void c6(Sink &s) { int x = 0; std::vector<Options> v; v.push_back({[&](int i) { x = i; }, "x", 2}); e6(v, s); } // expected-error {{a borrow of 'x' is stored in what 'e6' keeps, which outlives it [weavec-safe:escape]}}
void c7(Sink &s) { int x = 0; std::vector<Options> v; v.push_back({[&](int i) { x = i; }, "x", 2}); e7(v, s); } // expected-error {{a borrow of 'x' is stored in what 'e7' keeps, which outlives it [weavec-safe:escape]}}
void c8(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; e8(o, s); } // expected-error {{a borrow of 'x' is stored in what 'e8' keeps, which outlives it [weavec-safe:escape]}}
void c9(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; e9(o, s); } // expected-error {{a borrow of 'x' is stored in what 'e9' keeps, which outlives it [weavec-safe:escape]}}
void g1(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; f1(o, s); } // expected-error {{a borrow of 'x' is stored in what 'f1' keeps, which outlives it [weavec-safe:escape]}}
void g2(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; f2(o, s); } // expected-error {{a borrow of 'x' is stored in what 'f2' keeps, which outlives it [weavec-safe:escape]}}
void g3(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; f3(o, s); } // expected-error {{a borrow of 'x' is stored in what 'f3' keeps, which outlives it [weavec-safe:escape]}}
void g4(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; f4(o, s); } // expected-error {{a borrow of 'x' is stored in what 'f4' keeps, which outlives it [weavec-safe:escape]}}
void g5(Sink &s) { int x = 0; Options o{[&](int i) { x = i; }, "x", 2}; f5(o, s); } // expected-error {{a borrow of 'x' is stored in what 'f5' keeps, which outlives it [weavec-safe:escape]}}
}
namespace w47 {
struct Opt { std::string_view name; std::function<void(int)> on; };
struct Sink { std::vector<Opt> all; std::function<void(int)> f; void add(Opt o) { all.push_back(std::move(o)); } };
void run(Opt o) { o.on(1); }
void run2(const Opt &o) { o.on(1); }
void ext(Opt o);
void ext2(const Opt &o);
void put(Opt o, Sink &s) { s.f = std::move(o.on); }
void put2(const Opt &o, Sink &s) { s.f = o.on; }
int a() { int x = 0; run({"a", [&](int i) { x = i; }}); return x; }
int b() { int x = 0; run2({"a", [&](int i) { x = i; }}); return x; }
int c() { int x = 0; Opt o{"a", [&](int i) { x = i; }}; run(o); run2(o); return x; }
int d() { int x = 0; Opt o; o.name = "a"; o.on = [&](int i) { x = i; }; run(o); run2(o); return x; }
int e() { int x = 0; Opt o{.name = "a", .on = [&](int i) { x = i; }}; ext2(o); return x; }
int f(Sink &s) { int x = 0; Opt o{"a", [&](int i) { x = i; }}; put(o, s); return x; } // expected-error {{a borrow of 'x' is stored in 's', which outlives it [weavec-safe:escape]}}
int g(Sink &s) { int x = 0; Opt o{"a", [&](int i) { x = i; }}; put2(o, s); return x; } // expected-error {{a borrow of 'x' is stored in 's', which outlives it [weavec-safe:escape]}}
int h(Sink &s) { int x = 0; put({"a", [&](int i) { x = i; }}, s); return x; } // expected-error {{a borrow of 'x' is stored in 's', which outlives it [weavec-safe:escape]}}
int i(Sink &s) { int x = 0; put2({"a", [&](int i) { x = i; }}, s); return x; } // expected-error {{a borrow of 'x' is stored in 's', which outlives it [weavec-safe:escape]}}
int j(Sink &s) { int x = 0; Opt o{"a", [&](int i) { x = i; }}; s.add(o); return x; } // expected-error {{a borrow of 'x' is stored in 's', which outlives it [weavec-safe:escape]}}
int k() { int x = 0; Sink s; Opt o{"a", [&](int i) { x = i; }}; s.add(o); s.all[0].on(1); return x; }
}
