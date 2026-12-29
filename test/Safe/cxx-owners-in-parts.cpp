// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 189: a borrow of what a std::unique_ptr owns stays good when
// the pointer becomes a member of an element, of what std::make_unique makes, or
// of a struct that is moved, and ends with that.
#include <memory>
#include <vector>
#include <map>
#include <string>
#include <utility>
#include <optional>
#include <variant>
struct W { int v = 0; std::string s; };
struct Size { int w, h; };
struct Slot { std::unique_ptr<W> child; Size size; };
struct Named { std::string n; std::unique_ptr<W> child; Named(std::string a, std::unique_ptr<W> c) : n(std::move(a)), child(std::move(c)) {} };
struct C {
  std::vector<Slot> all; std::map<int, Slot> by; std::vector<std::pair<int, std::unique_ptr<W>>> pairs; std::vector<Named> named; std::optional<Slot> one;
  W &a() { auto c = std::make_unique<W>(); W &r = *c; all.push_back({std::move(c), {}}); return r; }
  W &b() { auto c = std::make_unique<W>(); W &r = *c; all.push_back(Slot{std::move(c), {1, 2}}); return r; }
  W &d() { auto c = std::make_unique<W>(); W &r = *c; Slot s{std::move(c), {1, 2}}; all.push_back(std::move(s)); return r; }
  W &e() { auto c = std::make_unique<W>(); W &r = *c; by.emplace(1, Slot{std::move(c), {1, 2}}); return r; } // expected-error {{'r' points into 'c', which was moved [weavec-safe:stale-borrow]}} // expected-error {{what is returned points into 'c', which does not outlive the function [weavec-safe:escape]}}
  W &f() { auto c = std::make_unique<W>(); W &r = *c; by[3] = Slot{std::move(c), {1, 2}}; return r; }
  W &g() { auto c = std::make_unique<W>(); W &r = *c; pairs.push_back({3, std::move(c)}); return r; }
  W &h() { auto c = std::make_unique<W>(); W &r = *c; pairs.emplace_back(3, std::move(c)); return r; }
  W &i() { auto c = std::make_unique<W>(); W &r = *c; named.push_back(Named("x", std::move(c))); return r; }
  W &j() { auto c = std::make_unique<W>(); W &r = *c; named.push_back({"x", std::move(c)}); return r; }
  W &k() { auto c = std::make_unique<W>(); W &r = *c; one = Slot{std::move(c), {}}; return r; }
  W &l() { auto c = std::make_unique<W>(); W &r = *c; all.push_back({.child = std::move(c), .size = {}}); return r; }
  W *m() { auto c = std::make_unique<W>(); W *r = c.get(); all.insert(all.begin(), {std::move(c), {}}); return r; }
  W &n() { auto c = std::make_unique<W>(); W &r = *c; { std::vector<Slot> t; t.push_back({std::move(c), {}}); } return r; } // expected-error {{'r' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{what is returned points into 't', which does not outlive the function [weavec-safe:escape]}}
  W &o() { auto c = std::make_unique<W>(); W &r = *c; Slot s{std::move(c), {}}; return r; } // expected-error {{what is returned points into 's.child', which does not outlive the function [weavec-safe:escape]}}
  W &p() { Slot s{std::make_unique<W>(), {}}; W &r = *s.child; all.push_back(std::move(s)); return r; }
  W &q() { Slot s{std::make_unique<W>(), {}}; W &r = *s.child; all.push_back({std::move(s.child), s.size}); return r; }
  W &r() { auto c = std::make_unique<W>(); W &r = *c; named.emplace_back("x", std::move(c)); return r; }
};
struct Drops { std::string n; explicit Drops(std::unique_ptr<W> c) : n(c->s) {} };
struct Swaps { std::unique_ptr<W> a; explicit Swaps(std::unique_ptr<W> c) : a(std::move(c)) { a = std::make_unique<W>(); } };
struct Clears { std::unique_ptr<W> a; void reset() { a.reset(); } explicit Clears(std::unique_ptr<W> c) : a(std::move(c)) { reset(); } };
struct Reads { std::unique_ptr<W> a; int n = 0; explicit Reads(std::unique_ptr<W> c) : a(std::move(c)) { n = a->v; } };
struct Base { std::unique_ptr<W> b; explicit Base(std::unique_ptr<W> c) : b(std::move(c)) {} };
struct Derived : Base { int k; Derived(int k, std::unique_ptr<W> c) : Base(std::move(c)), k(k) {} };
struct Branch { std::unique_ptr<W> l, r; Branch(std::unique_ptr<W> a, std::unique_ptr<W> b) : l(std::move(a)), r(std::move(b)) {} };
struct Copies { std::unique_ptr<W> a; Copies(std::unique_ptr<W> c) : a(std::move(c)) {} Copies(const Copies &o) : a(std::make_unique<W>(*o.a)) {} Copies(Copies &&o) : a(std::make_unique<W>(*o.a)) {} };
struct Nested { Slot s; std::string t; };
struct D {
  std::vector<Drops> drops; std::vector<Swaps> swaps; std::vector<Clears> clears; std::vector<Reads> reads; std::vector<Derived> derived; std::unique_ptr<Branch> top; std::vector<std::unique_ptr<Branch>> tops; std::vector<Nested> nested; std::vector<Copies> copies; Slot mine;
  W &a() { auto c = std::make_unique<W>(); W &r = *c; drops.emplace_back(std::move(c)); return r; } // expected-error {{'r' points into 'c', which was moved [weavec-safe:stale-borrow]}} // expected-error {{what is returned points into 'c', which does not outlive the function [weavec-safe:escape]}}
  W &b() { auto c = std::make_unique<W>(); W &r = *c; swaps.emplace_back(std::move(c)); return r; } // expected-error {{'r' points into 'c', which was moved [weavec-safe:stale-borrow]}} // expected-error {{what is returned points into 'c', which does not outlive the function [weavec-safe:escape]}}
  W &c() { auto c = std::make_unique<W>(); W &r = *c; clears.emplace_back(std::move(c)); return r; } // expected-error {{'r' points into 'c', which was moved [weavec-safe:stale-borrow]}} // expected-error {{what is returned points into 'c', which does not outlive the function [weavec-safe:escape]}}
  W &d() { auto c = std::make_unique<W>(); W &r = *c; reads.emplace_back(std::move(c)); return r; }
  W &e() { auto c = std::make_unique<W>(); W &r = *c; derived.emplace_back(1, std::move(c)); return r; }
  W &f() { auto c = std::make_unique<W>(); W &r = *c; top = std::make_unique<Branch>(std::move(c), nullptr); return r; }
  W &g() { auto c = std::make_unique<W>(); W &r = *c; tops.push_back(std::make_unique<Branch>(std::move(c), nullptr)); return r; }
  W &h() { auto c = std::make_unique<W>(); W &r = *c; nested.push_back({{std::move(c), {1, 2}}, "x"}); return r; }
  W &i() { auto c = std::make_unique<W>(); W &r = *c; copies.push_back(Copies(std::move(c))); return r; } // expected-error {{'r' points into 'copies', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  W &j() { auto c = std::make_unique<W>(); W &r = *c; mine = {std::move(c), {}}; return r; }
  W &k() { auto c = std::make_unique<W>(); W &r = *c; mine.child = std::move(c); return r; }
  W &l() { auto c = std::make_unique<W>(); W &r = *c; mine = {std::move(c), {}}; mine = {}; return r; } // expected-error {{'r' points into 'mine', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  int m() { auto c = std::make_unique<W>(); W &r = *c; tops.push_back(std::make_unique<Branch>(std::move(c), nullptr)); tops.clear(); return r.v; } // expected-error {{'r' points into 'tops', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  int n() { auto c = std::make_unique<W>(); W &r = *c; nested.push_back({{std::move(c), {1, 2}}, "x"}); nested.pop_back(); return r.v; } // expected-error {{'r' points into 'nested', which 'pop_back' may have changed [weavec-safe:stale-borrow]}}
  int o() { auto c = std::make_unique<W>(); W &r = *c; nested.push_back({{std::move(c), {1, 2}}, "x"}); nested.emplace_back(); return r.v; }
  int p() { auto c = std::make_unique<W>(); std::string &r = c->s; Slot s{std::move(c), {}}; s.child->s = "y"; return int(r.size()); }
  int q() { auto c = std::make_unique<W>(); std::string &r = c->s; Slot s{std::move(c), {}}; s.child.reset(); return int(r.size()); } // expected-error {{'r' points into 's.child', which 'reset' may have changed [weavec-safe:stale-borrow]}}
  int s() { auto c = std::make_unique<W>(); std::string &r = c->s; Slot s{std::move(c), {}}; Slot t = std::move(s); t.size = {}; return int(r.size()); }
  int t() { auto c = std::make_unique<W>(); std::string &r = c->s; Slot s{std::move(c), {}}; Slot t = std::move(s); t.child = nullptr; return int(r.size()); } // expected-error {{'r' points into 't.child', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  int u() { auto c = std::make_unique<W>(); std::string &r = c->s; std::pair<int, std::unique_ptr<W>> p(1, std::move(c)); p.second = nullptr; return int(r.size()); } // expected-error {{'r' points into 'p.second', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  int v() { auto c = std::make_unique<W>(); std::string &r = c->s; std::pair<int, std::unique_ptr<W>> p(1, std::move(c)); p.first = 3; return int(r.size()); }
  W &w() { Reads x(std::make_unique<W>()); W &r = *x.a; reads.push_back(std::move(x)); return r; }
  int x() { Reads x(std::make_unique<W>()); int &r = x.n; reads.push_back(std::move(x)); return r; } // expected-error {{'r' points into 'x', which was moved [weavec-safe:stale-borrow]}}
};
void eat(Slot s);
int z1() { auto c = std::make_unique<W>(); W &r = *c; eat({std::move(c), {}}); return r.v; } // expected-error {{'r' points into 'c', which was moved [weavec-safe:stale-borrow]}}
int z2() { auto c = std::make_unique<W>(); W &r = *c; Slot *s = new Slot{std::move(c), {}}; delete s; return r.v; } // expected-error {{'new' makes a block no object owns [weavec-safe:raw-owner]}} // expected-error {{'delete' releases a block by hand [weavec-safe:raw-owner]}} // expected-error {{'r' points into 'c', which was moved [weavec-safe:stale-borrow]}}
struct E {
  std::optional<Slot> one; std::variant<int, Slot> alt; Slot mine; std::unique_ptr<Branch> top;
  W &a() { auto c = std::make_unique<W>(); W &r = *c; Slot s{std::move(c), {}}; one = std::move(s); return r; }
  W &b() { auto c = std::make_unique<W>(); W &r = *c; alt = Slot{std::move(c), {}}; return r; }
  W &c() { auto c = std::make_unique<W>(); W &r = *c; alt = Slot{std::move(c), {}}; alt = 1; return r; } // expected-error {{'r' points into 'alt', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  W &d() { auto c = std::make_unique<W>(); W &r = *c; one = Slot{std::move(c), {}}; one.reset(); return r; } // expected-error {{'r' points into 'one', which 'reset' may have changed [weavec-safe:stale-borrow]}}
  W &e() { auto c = std::make_unique<W>(); W &r = *c; top = std::make_unique<Branch>(std::move(c), std::move(top->l)); return r; }
  W &f() { W &r = *top->l; top = std::make_unique<Branch>(std::move(top->l), nullptr); return r; }
  W &g() { W &r = *top->r; top = std::make_unique<Branch>(std::move(top->l), nullptr); return r; } // expected-error {{'r' points into 'top', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  W &h() { auto c = std::make_unique<W>(); W &r = *c; Slot t; t = Slot{std::move(c), {}}; return r; } // expected-error {{what is returned points into 't.child', which does not outlive the function [weavec-safe:escape]}}
  W &i() { auto c = std::make_unique<W>(); W &r = *c; Slot t; (t = Slot{std::move(c), {}}).size = {}; mine = std::move(t); return r; }
};
struct T { int v = 0; std::unique_ptr<T> l, r; T() = default; T(std::unique_ptr<T> a, std::unique_ptr<T> b) : l(std::move(a)), r(std::move(b)) {} };
struct R { std::unique_ptr<T> top;
  T &a() { T &x = *top->l; auto keep = std::move(top->l); top = std::move(keep); return x; }
  T &b() { T &x = *top->l->l; auto keep = std::move(top->l->r); top = std::move(keep); return x; } // expected-error {{'x' points into 'top', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  T &d() { T &x = *top->l->r; top->l = std::move(top->l->l); return x; } // expected-error {{'x' points into 'top', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  T &e(std::vector<std::unique_ptr<T>> &v) { T &x = *v[0]; T &y = *v[1]; top = std::move(v[1]); v.clear(); return y; } // expected-error {{'y' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  T &f() { T *n = top.get(); T &x = *n->l; n = n->l.get(); top = std::move(n->l); return x; } // expected-error {{'x' points into 'top', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  void rotate(std::unique_ptr<T> &n) { auto up = std::move(n->l); T &was = *n; n->l = std::move(up->r); up->r = std::move(n); n = std::move(up); was.v = 1; }
};
struct Shape { virtual ~Shape() = default; int id = 0; }; struct Circle : Shape { int r = 0; };
struct Holder { std::unique_ptr<Shape> s; int z; }; struct HC { std::unique_ptr<Shape> s; explicit HC(std::unique_ptr<Shape> x) : s(std::move(x)) {} };
struct U { std::vector<Holder> h; std::vector<HC> hc; std::vector<std::pair<std::string, std::unique_ptr<Shape>>> p;
  Circle &a() { auto c = std::make_unique<Circle>(); Circle &r = *c; h.push_back({std::move(c), 1}); return r; }
  Circle &b() { auto c = std::make_unique<Circle>(); Circle &r = *c; hc.emplace_back(std::move(c)); return r; }
  Circle &c() { auto c = std::make_unique<Circle>(); Circle &r = *c; hc.push_back(HC(std::move(c))); return r; }
  Circle &d() { auto c = std::make_unique<Circle>(); Circle &r = *c; p.emplace_back("x", std::move(c)); return r; }
  template <class S, class... A> S &add(A &&...a) { auto c = std::make_unique<S>(std::forward<A>(a)...); S &r = *c; p.push_back({"n", std::move(c)}); return r; }
  void e() { Circle &r = add<Circle>(); r.r = 4; }
  template <class S> S *f() { p.emplace_back("n", std::make_unique<S>()); return static_cast<S *>(p.back().second.get()); }
  Circle *g() { return f<Circle>(); }
};
