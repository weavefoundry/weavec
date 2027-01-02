// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// An object that has a borrow of something, and a callable that changes that
// (RFC 0053, amendment 252): its member functions take the two to be apart, so
// that who puts them there answers for it, wherever that is: a constructor, or
// a member function that is called later. And a function that keeps a callable
// that it is given, or not, and calls it at once.
#include <weavec.h>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace constructors {using V = std::vector<int>; using F = std::function<void(int)>;
struct Ref { const V &r; };
class A1 { public: A1(const V &v, F f) : m(v), f(std::move(f)) {} int go() { int n = 0; for (int c : m) { f(c); n += c; } return n; } private: const V &m; F f; };
class A2 { public: A2(V &v, F f) : m(v), f(std::move(f)) {} int go() { int n = 0; for (int c : m) { f(c); n += c; } return n; } private: V &m; F f; };
class A3 { public: A3(const V *WEAVEC_ESCAPES v, F f) : m(v), f(std::move(f)) {} int go() { int n = 0; for (int c : *m) { f(c); n += c; } return n; } private: const V *m; F f; };
class A4 { public: A4(std::span<const int> v, F f) : m(v), f(std::move(f)) {} int go() { int n = 0; for (int c : m) { f(c); n += c; } return n; } private: std::span<const int> m; F f; };
class A5 { public: A5(std::reference_wrapper<const V> v, F f) : m(v), f(std::move(f)) {} int go() { int n = 0; for (int c : m.get()) { f(c); n += c; } return n; } private: std::reference_wrapper<const V> m; F f; };
class A6 { public: A6(const V &v, F f) : m{v}, f(std::move(f)) {} int go() { int n = 0; for (int c : m.r) { f(c); n += c; } return n; } private: Ref m; F f; };
class A7 { public: A7(const V &v, F f) : m(v.begin()), e(v.end()), f(std::move(f)) {} int go() { int n = 0; for (auto i = m; i != e; ++i) { f(*i); n += *i; } return n; } private: V::const_iterator m, e; F f; };
class A8 { public: A8(const V &v, const F &WEAVEC_ESCAPES f) : m(v), f(f) {} int go() { int n = 0; for (int c : m) { f(c); n += c; } return n; } private: const V &m; F f; };
class A9 { public: A9(const V &v, const F &WEAVEC_ESCAPES f) : m(v), f(f) {} int go() { int n = 0; for (int c : m) { f(c); n += c; } return n; } private: const V &m; const F &f; };
template <class G> class T1 { public: T1(const V &v, G f) : m(v), f(std::move(f)) {} int go() { int n = 0; for (int c : m) { f(c); n += c; } return n; } private: const V &m; G f; };
int b1() { V v; A1 a(v, [&v](int p) { v.push_back(p); }); return a.go(); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
int b2() { V v; A2 a(v, [&v](int p) { v.push_back(p); }); return a.go(); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
int b3() { V v; A3 a(&v, [&v](int p) { v.push_back(p); }); return a.go(); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
int b4() { V v; A4 a(v, [&v](int p) { v.push_back(p); }); return a.go(); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
int b5() { V v; A5 a(v, [&v](int p) { v.push_back(p); }); return a.go(); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
int b6() { V v; A6 a(v, [&v](int p) { v.push_back(p); }); return a.go(); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
int b7() { V v; A7 a(v, [&v](int p) { v.push_back(p); }); return a.go(); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
int b8() { V v; A8 a(v, [&v](int p) { v.push_back(p); }); return a.go(); } // expected-error {{a temporary is kept by 'A8' [weavec-safe:escape]}} // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}} // expected-error {{'a' points into a temporary 'F', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
int b9() { V v; F f = [&v](int p) { v.push_back(p); }; A9 a(v, f); return a.go(); } // expected-error {{'f' may change 'v', which is passed with it [weavec-safe:call-alias]}}
int c1() { V v; T1 a(v, [&v](int p) { v.push_back(p); }); return a.go(); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
int d1() { V v; auto a = A1(v, [&v](int p) { v.push_back(p); }); return a.go(); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
int d2() { V v; return A1(v, [&v](int p) { v.push_back(p); }).go(); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
int d3() { V v; std::optional<A1> a; a.emplace(v, [&v](int p) { v.push_back(p); }); return a->go(); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
int d4() { V v; F f = [&v](int p) { v.push_back(p); }; A1 a{v, f}; return a.go(); } // expected-error {{'f' may change 'v', which is passed with it [weavec-safe:call-alias]}}
int g1() { V v; int n = 0; A1 a(v, [&n](int p) { n += p; }); return a.go() + n; }
int g2() { V v; int n = 0; A2 a(v, [&n](int p) { n += p; }); return a.go() + n; }
int g3() { V v; int n = 0; A3 a(&v, [&n](int p) { n += p; }); return a.go() + n; }
int g4() { V v; int n = 0; A4 a(v, [&n](int p) { n += p; }); return a.go() + n; }
int g5() { V v, w; A1 a(v, [&w](int p) { w.push_back(p); }); return a.go() + int(w.size()); }
int g6() { V v; int n = 0; A1 a(v, [&v, &n](int p) { n += int(v.size()) + p; }); return a.go() + n; }
}
namespace calls_and_keeps {struct Reg { std::vector<int> v; };
int walk(const Reg &reg, std::function<void(int)> trace) { int n = 0; for (const auto &c : reg.v) { trace(c); n += c; } return n; }
int walk2(const std::vector<int> &v, std::function<void(int)> trace) { int n = 0; for (const auto &c : v) { trace(c); n += c; } return n; }
int walk3(const Reg &reg, std::function<void(int)> trace);
int m1() { Reg r; return walk(r, [&r](int p) { r.v.push_back(p); }); } // expected-error {{the lambda may change 'r.v', which is passed with it [weavec-safe:call-alias]}} // expected-error {{the lambda is kept by what 'walk' keeps and captures 'r' by reference [weavec-safe:escape]}}
int m2() { Reg r; return walk2(r.v, [&r](int p) { r.v.push_back(p); }); } // expected-error {{the lambda may change 'r.v', which is passed with it [weavec-safe:call-alias]}} // expected-error {{the lambda is kept by what 'walk2' keeps and captures 'r' by reference [weavec-safe:escape]}}
int m3() { Reg r; return walk3(r, [&r](int p) { r.v.push_back(p); }); } // expected-error {{the lambda may change 'r.v', which is passed with it [weavec-safe:call-alias]}} // expected-error {{the lambda is kept by what 'walk3' keeps and captures 'r' by reference [weavec-safe:escape]}}
int m4() { std::vector<int> v; return walk2(v, [&v](int p) { v.push_back(p); }); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}} // expected-error {{the lambda is kept by what 'walk2' keeps and captures 'v' by reference [weavec-safe:escape]}}
struct K { K(const std::vector<int> &v, std::function<void(int)> t) { for (const auto &c : v) t(c); } };
void m5() { std::vector<int> v; K k(v, [&v](int p) { v.push_back(p); }); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
struct L { std::vector<int> own; std::function<void(int)> f; L(const std::vector<int> &v, std::function<void(int)> t) : own(v), f(std::move(t)) {} void go() { for (int i : own) f(i); } };
void m6() { std::vector<int> v; L k(v, [&v](int p) { v.push_back(p); }); k.go(); }
}
namespace functions {using V = std::vector<int>; using F = std::function<void(int)>;
int walk(const V &v, F f) { int n = 0; for (int c : v) { f(c); n += c; } return n; }
struct S { V own; F k; int walk(F f) { int n = 0; for (int c : own) { f(c); n += c; } return n; } int walk2(const V &v, F f) { int n = 0; for (int c : v) { f(c); n += c; } return n; } void on(const V &v, F f) { k = std::move(f); own = v; } };
int a1() { auto p = std::make_shared<V>(); return walk(*p, [p](int c) { p->push_back(c); }); } // expected-error {{the lambda may change 'p', which is passed with it [weavec-safe:call-alias]}}
int a4() { auto p = std::make_shared<S>(); return p->walk([p](int c) { p->own.push_back(c); }); } // expected-error {{the lambda may change 'p', which is passed with it [weavec-safe:call-alias]}} // expected-error {{'p->own' is reached through a 'std::shared_ptr', and 'push_back' may change what it owns [weavec-safe:owner-path]}}
int a5() { auto p = std::make_shared<V>(); S s; return s.walk2(*p, [p](int c) { p->push_back(c); }); } // expected-error {{the lambda may change 'p', which is passed with it [weavec-safe:call-alias]}}
int a6() { auto p = std::make_shared<V>(); S s; s.on(*p, [p](int c) { p->push_back(c); }); return 0; }
int a7() { auto p = std::make_shared<V>(); const V &v = *p; return walk(v, [p](int c) { p->push_back(c); }); } // expected-error {{the lambda may change 'p', which is passed with it [weavec-safe:call-alias]}}
int a8() { auto p = std::make_shared<V>(); F f = [p](int c) { p->push_back(c); }; return walk(*p, f); } // expected-error {{'f' may change 'p', which is passed with it [weavec-safe:call-alias]}}
int a9() { auto p = std::make_shared<V>(); F f = [p](int c) { p->push_back(c); }; int n = 0; for (int c : *p) { f(c); n += c; } return n; } // expected-error {{the loop over '*p' continues after the call of 'f', which changes 'p' [weavec-safe:stale-borrow]}}
int b1(const std::shared_ptr<V> &p) { return walk(*p, [p](int c) { p->push_back(c); }); } // expected-error {{the lambda may change 'p', which is passed with it [weavec-safe:call-alias]}}
int b2(const std::shared_ptr<V> &p, const std::shared_ptr<V> &q) { return walk(*p, [q](int c) { q->push_back(c); }); }
}
namespace later {using V = std::vector<int>; using F = std::function<void(int)>;
class A { public: A(const V &v, F f) : m(v), f(std::move(f)) {} int go() { int n = 0; for (int c : m) { if (f) f(c); n += c; } return n; } int go2(int d) { int n = 0; for (int c : m) { if (d > 0) go2(d - 1); n += c; } return n; } private: const V &m; F f; };
class B { public: explicit B(const V &v) : m(v) {} void set(F g) { f = std::move(g); } int go() { int n = 0; for (int c : m) { if (f) f(c); n += c; } return n; } private: const V &m; F f; };
int a1() { V v{1}; A a(v, nullptr); int n = 0; for (int c : v) n += a.go() + c; return n; }
int a2() { V v{1}; int k = 0; A a(v, [&k](int c) { k += c; }); int n = 0; for (int c : v) n += a.go() + c; return n + k; }
int a3() { V v{1}, w; A a(v, [&w](int c) { w.push_back(c); }); int n = 0; for (int c : v) n += a.go() + c; return n + (int)w.size(); }
int a4() { V v{1}, w{2}; A a(v, [&w](int c) { w.push_back(c); }); int n = 0; for (int c : w) n += a.go() + c; return n; } // expected-error {{the loop over 'w' continues after the call to 'go', which may call the lambda, which changes 'w' [weavec-safe:stale-borrow]}}
int a5(F f) { V v{1}; A a(v, std::move(f)); int n = 0; for (int c : v) n += a.go() + c; return n; }
int a6(const F &f) { V v{1}; A a(v, f); int n = 0; for (int c : v) n += a.go() + c; return n; }
int a7(const V &v, const F &f) { A a(v, f); int n = 0; for (int c : v) n += a.go() + c; return n; }
int b1() { V v{1}; B b(v); b.set([&v](int c) { v.push_back(c); }); return b.go(); } // expected-error {{the lambda may change 'v', which 'b' refers to [weavec-safe:call-alias]}}
int b2() { V v{1}, w; B b(v); b.set([&w](int c) { w.push_back(c); }); int n = 0; for (int c : v) n += b.go() + c; return n + (int)w.size(); }
int b3() { V v{1}, w; B b(v); b.set([&w](int c) { w.push_back(c); }); int n = 0; for (int c : w) n += b.go() + c; return n + (int)w.size(); } // expected-error {{the loop over 'w' continues after the call to 'go', which may call the lambda, which changes 'w' [weavec-safe:stale-borrow]}}
int b4() { V v{1}; B b(v); int n = 0; for (int c : v) n += b.go() + c; return n; }
class D { public: void look(const V &WEAVEC_ESCAPES v) { m = &v; } void set(F g) { f = std::move(g); } void on(F g) { h.push_back(std::move(g)); } int go() { int n = 0; if (m) for (int c : *m) { if (f) f(c); n += c; } return n; } private: const V *WEAVEC_BORROWED m = nullptr; F f; std::vector<F> h; };
int c1() { V v{1}; D d; d.look(v); d.set([&v](int c) { v.push_back(c); }); return d.go(); } // expected-error {{the lambda may change 'v', which 'd' refers to [weavec-safe:call-alias]}}
int c2() { V v{1}; D d; d.set([&v](int c) { v.push_back(c); }); d.look(v); return d.go(); } // expected-error {{the lambda may change 'v', which 'd' refers to [weavec-safe:call-alias]}}
int c3() { V v{1}; D d; d.set([&v](int c) { v.push_back(c); }); d.on([&v](int c) { v.push_back(c); }); return d.go(); }
int c4() { V v{1}, w; D d; d.look(v); d.set([&w](int c) { w.push_back(c); }); d.on([&w](int c) { w.push_back(c); }); return d.go(); }
int c5() { V v{1}, w; D d; d.look(v); for (int i = 0; i < 3; ++i) d.on([&w](int c) { w.push_back(c); }); return d.go(); }
int c6() { V v{1}; D d; d.look(v); d.set([&v](int c) { (void)v.size(); (void)c; }); d.on([&v](int c) { (void)v.size(); (void)c; }); return d.go(); }
int c7() { V v{1}; auto d = std::make_unique<B>(v); d->set([&v](int c) { v.push_back(c); }); return d->go(); } // expected-error {{the lambda may change 'v', which 'd' refers to [weavec-safe:call-alias]}} // expected-error {{the lambda is kept by what 'set' keeps and captures 'v' by reference [weavec-safe:escape]}}
int c8() { V v{1}; V w; B d(v); d.set([&w](int c) { w.push_back(c); }); return d.go(); }
}
