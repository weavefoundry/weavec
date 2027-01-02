// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 257: an object that the library, a base or a default
// argument gives a temporary, by the constructor that takes it: by all that it
// does with its parameter, or by the types where that is not known.
#include <any>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>
namespace forms {
struct Keep {
  const std::string &r;
  explicit Keep(const std::string &r) : r(r) {}
  std::size_t n() const { return r.size(); }
};
struct Two {
  Keep a;
  int k;
  Two(const std::string &s, int k) : a(s), k(k) {}
};
struct Dflt {
  const std::string &r;
  explicit Dflt(const std::string &r = "dflt") : r(r) {}
};
struct Opt {
  std::optional<std::string_view> v;
  explicit Opt(const std::string &s) : v(s) {}
};
struct Vec {
  std::vector<std::string_view> v;
  explicit Vec(const std::string &s) { v.push_back(s); }
};
struct Fn {
  std::function<std::size_t()> f;

  // expected-error@+1 {{the lambda is kept by 'f' and captures 's' by reference [weavec-safe:escape]}}
  explicit Fn(const std::string &s) : f([&s] { return s.size(); }) {}
};
struct FnC {
  std::function<std::size_t()> f;
  explicit FnC(const std::string &s) : f([s] { return s.size(); }) {}
};
struct Tup {
  std::tuple<const std::string &, int> t;
  explicit Tup(const std::string &s) : t(s, 1) {}
};
struct Kid {
  std::unique_ptr<Keep> k;
  explicit Kid(const std::string &s) : k(std::make_unique<Keep>(s)) {}
};
struct Helper {
  std::string_view v;
  explicit Helper(const std::string &s) : v(cut(s)) {}
  static std::string_view cut(std::string_view s) { return s.substr(0, 1); }
};
struct Tern {
  std::string_view v;
  Tern(const std::string &s, bool b)
      : v(b ? std::string_view(s) : std::string_view()) {}
};
struct Moved {
  std::string s;
  explicit Moved(std::string &&s) : s(std::move(s)) {}
};
struct RRef {
  std::string &&s;
  explicit RRef(std::string &&s) : s(std::move(s)) {}
};
struct Init {
  std::string s;
  std::string_view v;
  explicit Init(const std::string &in) : s(in), v() {}
};
int b1() {

  // expected-error@+1 {{the new 'Two' would refer to a temporary 'std::string' that 'make_unique' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto t = std::make_unique<Two>("x", 1);
  return (int)t->a.n();
}
int b2() {
  std::deque<Opt> d;

  // expected-error@+1 {{the new 'Opt' would refer to a temporary 'std::string' that 'emplace_back' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  d.emplace_back("x");
  return (int)d[0].v->size();
}
int b3() {
  std::deque<Vec> d;

  // expected-error@+1 {{the new 'Vec' may refer to a temporary 'std::string' that 'emplace_back' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  d.emplace_back("x");
  return (int)d[0].v[0].size();
}
int b4() {

  // expected-error@+1 {{the new 'Tup' would refer to a temporary 'std::string' that 'make_shared' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto t = std::make_shared<Tup>("x");
  return (int)std::get<0>(t->t).size();
}
int b5() {

  // expected-error@+1 {{the new 'Kid' may refer to a temporary 'std::string' that 'make_shared' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto t = std::make_shared<Kid>("x");
  return (int)t->k->n();
}
int b6() {

  // expected-error@+1 {{the new 'Helper' may refer to a temporary 'std::string' that 'make_shared' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto t = std::make_shared<Helper>("x");
  return (int)t->v.size();
}
int b7(bool b) {

  // expected-error@+1 {{the new 'Tern' may refer to a temporary 'std::string' that 'make_shared' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto t = std::make_shared<Tern>("x", b);
  return (int)t->v.size();
}
int b8() {

  // expected-error@+1 {{the new 'RRef' would refer to a temporary 'std::string' that 'make_shared' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto t = std::make_shared<RRef>("x");
  return (int)t->s.size();
}
int b9() {
  std::unordered_map<int, Keep> m;
  m.emplace(std::piecewise_construct, std::forward_as_tuple(1),
            std::forward_as_tuple("x"));

  // expected-error@+1 {{'m' points into a temporary 'int', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return (int)m.at(1).n();
}
int b10() {

  // expected-error@+1 {{the new 'Keep' would refer to a temporary 'std::string' that 'pair' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  std::pair<int, Keep> p(1, "x");
  return (int)p.second.n();
}
int b11() {

  // expected-error@+1 {{the new 'Keep' would refer to a temporary 'std::string' that 'tuple' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  std::tuple<Keep, int> p("x", 1);
  return (int)std::get<0>(p).n();
}
int b12() {
  std::any a;

  // expected-error@+1 {{the new 'Keep' would refer to a temporary 'std::string' that 'emplace' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  a.emplace<Keep>("x");
  return (int)std::any_cast<Keep &>(a).n();
}
int b13() {

  // expected-error@+1 {{the new 'Keep' would refer to a temporary 'std::string' that 'make_any' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  std::any a = std::make_any<Keep>("x");
  return (int)std::any_cast<Keep &>(a).n();
}
int b14() {
  std::unique_ptr<Keep> k(std::make_unique<Keep>(std::string("x") + "y"));

  // expected-error@+1 {{'k' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return (int)k->n();
}
int b15() {
  const char *s = "abc";

  // expected-error@+1 {{the new 'Keep' would refer to a temporary 'std::string' that 'allocate_shared' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto k = std::allocate_shared<Keep>(std::allocator<Keep>(), s);
  return (int)k->n();
}
int b16() {

  // expected-error@+1 {{the new 'Dflt' would refer to a temporary 'std::string' that 'make_unique' makes of a default argument, which is gone when the call returns [weavec-safe:escape]}}
  auto k = std::make_unique<Dflt>();
  return (int)k->r.size();
}
int b17() {
  std::map<std::string, Keep, std::less<>> m;

  // expected-error@+1 {{the new 'Keep' would refer to a temporary 'std::string' that 'emplace' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  m.emplace("k", "v");
  return (int)m.at("k").n();
}
struct B : Keep {

  // expected-error@+1 {{the 'Keep' would keep a borrow of a temporary 'std::string', which ends before it [weavec-safe:escape]}}
  B() : Keep("x") {}
};
int g1() {
  auto t = std::make_shared<FnC>("x");
  return (int)t->f();
}
int g2() {
  auto t = std::make_shared<Moved>("x");
  return (int)t->s.size();
}
int g3() {
  auto t = std::make_shared<Init>("x");
  return (int)t->s.size();
}
int g4() {
  const std::string s = "x";
  std::map<int, Two> m;
  m.try_emplace(1, s, 2);
  return (int)m.at(1).a.n();
}
int g5() {
  static const std::string s = "x";
  auto t = std::make_unique<Kid>(s);
  return (int)t->k->n();
}
int g6(const std::vector<std::string> &all) {
  std::map<int, Opt> m;
  int i = 0;
  for (const std::string &s : all)
    m.emplace(i++, s);
  return m.empty() ? 0 : (int)m.at(0).v->size();
}
std::size_t len(const Keep &k) { return k.n(); }
int g7() { return (int)len(Keep("x")); }
} // namespace forms
namespace bases {
struct Keep {
  const std::string &r;
  explicit Keep(const std::string &r) : r(r) {}
  std::size_t n() const { return r.size(); }
};
struct Dflt {
  const std::string &r;
  explicit Dflt(const std::string &r = "dflt") : r(r) {}
};
int b1() {
  Dflt d;

  // expected-error@+1 {{'d' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return (int)d.r.size();
}
struct B : Keep {

  // expected-error@+1 {{the 'Keep' would keep a borrow of a temporary 'std::string', which ends before it [weavec-safe:escape]}}
  B() : Keep("x") {}
};
struct C {
  Keep k;

  // expected-error@+1 {{a borrow of a temporary 'std::string' is stored in 'k', which outlives it [weavec-safe:escape]}}
  C() : k("x") {}
};
struct D {

  // expected-error@+1 {{'k' would keep a borrow of a temporary 'std::string', which ends before it [weavec-safe:escape]}}
  Keep k{"x"};
};
struct E {

  // expected-error@+1 {{'v' would keep a borrow of a temporary 'std::string', which ends before it [weavec-safe:escape]}}
  std::string_view v = std::string("x");
};
struct F {
  std::string_view v;

  // expected-error@+1 {{a borrow of a temporary 'std::string' is stored in 'v', which outlives it [weavec-safe:escape]}}
  F() : v(std::string("x")) {}
};
struct H {
  std::unique_ptr<Keep> k;

  // expected-error@+1 {{the new 'Keep' would refer to a temporary 'std::string' that 'make_unique' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  H() : k(std::make_unique<Keep>("x")) {}
};
int b2() { return (int)B().n(); }
int b3() {
  D d;
  return (int)d.k.n();
}
struct Agg {
  const std::string &r;
  int k;
};
int b4() {
  Agg a{"x", 1};
  return (int)a.r.size();
}
int b5() {
  Agg a("x", 1);

  // expected-error@+1 {{'a' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return (int)a.r.size();
}
int b6() {

  // expected-error@+1 {{the new 'Agg' would refer to a temporary 'std::string' that 'make_unique' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto a = std::make_unique<Agg>("x", 1);
  return (int)a->r.size();
}
int b7() {
  std::vector<Agg> a;

  // expected-error@+1 {{the new 'Agg' would refer to a temporary 'std::string' that 'emplace_back' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  a.emplace_back("x", 1);
  return (int)a[0].r.size();
}

// expected-error@+1 {{what is returned points into a temporary 'std::string', which does not outlive the function [weavec-safe:escape]}}
Keep b8() { return Keep("x"); }

// expected-error@+1 {{the new 'Keep' would refer to a temporary 'std::string' that 'make_unique' makes of this, which is gone when the call returns [weavec-safe:escape]}}
std::unique_ptr<Keep> b9() { return std::make_unique<Keep>("x"); }
int b10() {
  Keep *p = nullptr;
  Keep k = Keep("x");

  // expected-error@+1 {{'k' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  p = &k;

  // expected-error@+1 {{'p' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return (int)p->n();
}
} // namespace bases
namespace bodies {
std::string_view first(const std::string &s) {
  return std::string_view(s).substr(0, 1);
}
std::string_view none(const std::string &s) {
  return s.empty() ? "empty" : "full";
}
struct A {
  std::string_view v;
  explicit A(const std::string &s) : v(first(s)) {}
};
struct B {
  std::string n;
  std::string_view v;
  explicit B(const std::string &s) : n(s), v(none(s)) {}
};
struct C {
  std::function<int()> f;
  explicit C(const std::string &s) : f([s] { return (int)s.size(); }) {}
};
struct D {
  std::function<int()> f;
  explicit D(const std::string &s) : f([n = s.size()] { return (int)n; }) {}
};
struct E {
  std::function<int()> f;
  explicit E(const std::string &s)

      // expected-error@+1 {{the lambda is kept by 'f' and captures 'v', which holds a borrow [weavec-safe:escape]}}
      : f([v = std::string_view(s)] { return (int)v.size(); }) {}
};
struct F {
  std::string n;
  std::vector<std::string> all;
  const F *up = nullptr;
  explicit F(const std::string &s) {
    n = s;
    all.push_back(s);
    if (!s.empty())
      n += s;
  }
};
struct G {
  std::string n;
  std::string_view v;
  explicit G(const std::string &s) {
    n = s;
    v = s;
  }
};
struct H {
  std::string n;
  std::string_view v;
  explicit H(const std::string &s) {
    n = s;
    std::string_view w = s;
    v = w;
  }
};
struct I {
  std::map<std::string, std::string_view> m;
  explicit I(const std::string &s) { m[s] = "x"; }
};
struct J {
  std::map<std::string, std::string_view> m;
  explicit J(const std::string &s) { m["x"] = s; }
};
struct K {
  std::string n;
  const std::map<std::string, int> &t;
  K(const std::string &n, const std::map<std::string, int> &t) : n(n), t(t) {}
  int get() const { return t.at(n); }
};
struct L {
  std::string_view text;
  std::size_t n;
  L(std::string_view text, const std::string &sep)
      : text(text), n(text.find(sep)) {}
};
int b1() {

  // expected-error@+1 {{the new 'A' may refer to a temporary 'std::string' that 'make_shared' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto t = std::make_shared<A>("x");
  return (int)t->v.size();
}
int g1() {
  auto t = std::make_shared<B>("x");
  return (int)t->v.size();
}
int g2() {
  auto t = std::make_shared<C>("x");
  return t->f();
}
int g3() {
  auto t = std::make_shared<D>("x");
  return t->f();
}
int b2() {

  // expected-error@+1 {{the new 'E' may refer to a temporary 'std::string' that 'make_shared' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto t = std::make_shared<E>("x");
  return t->f();
}
int g4() {
  auto t = std::make_shared<F>("x");
  return (int)t->n.size();
}
int b3() {

  // expected-error@+1 {{the new 'G' would refer to a temporary 'std::string' that 'make_shared' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto t = std::make_shared<G>("x");
  return (int)t->v.size();
}
int b4() {

  // expected-error@+1 {{the new 'H' may refer to a temporary 'std::string' that 'make_shared' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto t = std::make_shared<H>("x");
  return (int)t->v.size();
}
int g5() {

  // expected-error@+1 {{the new 'I' may refer to a temporary 'std::string' that 'make_shared' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto t = std::make_shared<I>("x");
  return (int)t->m.size();
}
int b5() {

  // expected-error@+1 {{the new 'J' may refer to a temporary 'std::string' that 'make_shared' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto t = std::make_shared<J>("x");
  return (int)t->m.size();
}
int g6(const std::map<std::string, int> &t) {
  auto k = std::make_unique<K>("x", t);
  return k->get();
}
int g7(const std::string &s) {
  auto k = std::make_unique<L>(s, ",");
  return (int)k->n;
}
int g8() {
  B b("x");
  C c("y");
  F f(std::string("z"));
  return (int)b.v.size() + c.f() + (int)f.n.size();
}
int b6() {
  E e(std::string("x"));
  return e.f();
}
} // namespace bodies
