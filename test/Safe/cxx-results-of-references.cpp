// RFC 0053 amendment 129: a view that a function returns of what a reference
// parameter names is one that its callers see: by its body, or by its
// declaration.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using S = std::string;
using V = std::string_view;
std::optional<V> find(const std::map<S, S> &m, V k) {
  auto it = m.find(S(k));
  if (it == m.end())
    return std::nullopt;
  return it->second; // expected-error {{what is returned points into 'm', which the declaration of 'find' does not show [weavec-safe:escape]}}
}
char a9() {
  std::map<S, S> m{{"a", "b"}};
  auto r = find(m, "a");
  m.clear();
  return (*r)[0];
}
char a10() {
  auto r = find(std::map<S, S>{{"a", "b"}}, "a");
  return (*r)[0];
}
std::optional<V> find2(const std::map<S, S> &m, V k) {
  auto it = m.find(S(k));
  if (it == m.end())
    return std::nullopt;
  return V(it->second); // expected-error {{what is returned points into 'm', which the declaration of 'find2' does not show [weavec-safe:escape]}}
}
V find3(const std::map<S, S> &m, V k) {
  auto it = m.find(S(k));
  if (it == m.end())
    return {};
  return it->second; // expected-error {{what is returned points into 'm', which the declaration of 'find3' does not show [weavec-safe:escape]}}
}
std::optional<V> find4(const std::map<S, S> &m, V k) {
  auto it = m.find(S(k));
  if (it == m.end())
    return std::nullopt;
  std::optional<V> r = it->second;
  return r; // expected-error {{what is returned points into 'm', which the declaration of 'find4' does not show [weavec-safe:escape]}}
}
std::optional<V> find5(const std::vector<S> &m, V k) {
  return m[0]; // expected-error {{what is returned points into 'm', which the declaration of 'find5' does not show [weavec-safe:escape]}}
}
std::optional<V> find6(const S &m, V k) {
  return m; // expected-error {{what is returned points into 'm', which the declaration of 'find6' does not show [weavec-safe:escape]}}
}
std::optional<V> find7(const S &m, V k) {
  return std::optional<V>(m); // expected-error {{what is returned points into 'm', which the declaration of 'find7' does not show [weavec-safe:escape]}}
}
std::optional<V> find8(const S &m, V k) {
  return std::optional<V>(V(m)); // expected-error {{what is returned points into 'm', which the declaration of 'find8' does not show [weavec-safe:escape]}}
}
std::vector<V> find9(const S &m, V k) {
  return {V(m)}; // expected-error {{what is returned points into 'm', which the declaration of 'find9' does not show [weavec-safe:escape]}}
}
struct A {
  S own;
  V held;
  V m1(const S &k) const { return k; }
  V m2(const S &k, V d) const { return k; }
  std::optional<V> m3(const S &k) const { return k; }
  static V m4(const S &k, V d) { return k; }
  const S &m5(const S &k, V d) const { return k; }
  V m6(const std::vector<S> &k) const { return k[0]; }
  V m7(S &k) { return k; }
};
V ext(const S &m, V k);
char c0(A &a) {
  V v = a.m1(S("tmp"));
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char c1(A &a) {
  V v = a.m2(S("tmp"), "a");
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char c2(A &a) {
  V v = *a.m3(S("tmp"));
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char c3(A &a) {
  V v = a.m4(S("tmp"), "a");
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char c4(A &a) {
  const S &v = a.m5(S("tmp"), "a");
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char c5() {
  V v = ext(S("tmp"), "a");
  return v[0];
}
char c6(A &a) {
  V v = a.m6({"a"});
  return v[0]; // expected-error {{'v' points into a temporary 'std::vector<S>', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char b1() {
  int n = 0;
  auto f = [&](const S &s) {
    ++n;
    return V(s);
  };
  V v = f(S("tmp"));
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char b2() {
  std::function<V(const S &)> f = [](const S &s) { return V(s); };
  V v = f(S("tmp"));
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
V id(const S &s) {
  return s;
}
char b3() {
  V (*f)(const S &) = id;
  V v = f(S("tmp"));
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char b4() {
  V (*f)(const S &) = +[](const S &s) { return V(s); };
  V v = f(S("tmp"));
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
template <class F>
char ap(F f) {
  V v = f(S("tmp"));
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char b5() {
  return ap([](const S &s) { return V(s); });
}
char b6() {
  return ap(id);
}
template <class F>
char ap2(F f) {
  S t = "a";
  V v = f(t);
  t = "b";
  return v[0]; // expected-error {{'v' points into 't', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char b7() {
  int k = 0;
  return ap2([&](const S &s) {
    ++k;
    return V(s);
  });
}
struct Fn {
  int n = 0;
  V operator()(const S &s) const { return s; }
};
char b8() {
  Fn f;
  V v = f(S("tmp"));
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
struct Vis {
  virtual ~Vis() = default;
  virtual V name(const S &s) const = 0;
};
struct Vis2 : Vis {
  V name(const S &s) const override { return s; } // expected-error {{what is returned points into 's', which the declaration of 'name' does not show [weavec-safe:escape]}}
}; // error here
char b9(const Vis &v) {
  V x = v.name(S("tmp"));
  return x[0];
}
struct Mem {
  S own;
  V pick(bool b, const S &k WEAVEC_LIFETIMEBOUND) const {
    return b ? V(k) : V(own); // expected-error {{what is returned points into 'own', and only a parameter is marked WEAVEC_LIFETIMEBOUND [weavec-safe:escape]}}
  }
}; // error: own
char b10() {
  S k = "k";
  V v;
  {
    Mem m{"abc"};
    v = m.pick(false, k);
  }
  return v[0];
}
struct W {
  V v;
};
W mk(const S &s, V d) {
  return {s}; // expected-error {{what is returned points into 's', which the declaration of 'mk' does not show [weavec-safe:escape]}}
}
char b11() {
  W w = mk(S("tmp"), "a");
  return w.v[0];
}
static W mk2(const S &s, V d) {
  return {s};
}
char b12() {
  W w = mk2(S("tmp"), "a");
  return w.v[0]; // expected-error {{'w' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
const char *cp(const S &s, V d) {
  return s.c_str();
}
char b13() {
  const char *w = cp(S("tmp"), "a");
  return *w; // expected-error {{'w' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
const char *cpx(const S &s, V d);
char b14() {
  const char *w = cpx(S("tmp"), "a");
  return *w; // expected-error {{'w' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
const S &rx(const std::map<S, S> &s, V d);
char b15() {
  const S &w = rx({{"a", "b"}}, "a");
  return w[0]; // expected-error {{'w' points into a temporary 'std::map<S, S>', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
// ok
V trim(V s) {
  while (!s.empty() && s[0] == ' ')
    s.remove_prefix(1);
  return s;
}
static V got(const std::map<S, S> &m, const S &k, V d) {
  auto it = m.find(k);
  return it == m.end() ? d : V(it->second);
}
char g1() {
  std::map<S, S> m;
  V v = got(m, "a", "dflt");
  return trim(v)[0];
}
char g2() {
  std::map<S, S> m;
  S d = "x";
  V v = got(m, "a", d);
  m["q"] = "y";
  return v[0]; // expected-error {{'v' points into 'm', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
struct Cfg {
  std::map<S, S> m;
  V get(const S &k, V d) const;
  const S &at(const S &k) const { return m.at(k); }
  V at2(const S &k) const { return m.at(k); }
};
V Cfg::get(const S &k, V d) const {
  auto it = m.find(k);
  return it == m.end() ? d : V(it->second);
}
char g3() {
  Cfg c;
  V v = c.get("a", "b");
  V w = c.at2("a");
  const S &r = c.at("a");
  return v[0] + w[0] + r[0];
}
V lit(int k, const S &x) {
  switch (k) {
  case 0:
    return "zero";
  default:
    return "other";
  }
}
V unseen(int k, const S &x);
void side();
char g4() {
  V w = lit(1, S("tmp"));
  V v = unseen(1, S("tmp"));
  side();
  return w[0] + v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
static V rec(const S &s, int n) {
  return n == 0 ? V(s) : rec(s, n - 1);
}
char g5() {
  S s = "a";
  V v = rec(s, 3);
  return v[0];
}
char b16() {
  V v = rec(S("tmp"), 3);
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
static V even(const S &s, V o, int n);
static V odd(const S &s, V o, int n) {
  return n == 0 ? o : even(s, o, n - 1);
}
static V even(const S &s, V o, int n) {
  return n == 0 ? V(s) : odd(s, o, n - 1);
}
char b17() {
  V v = odd(S("tmp"), "a", 3);
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
struct Vis4 {
  virtual ~Vis4() = default;
  virtual V name(const S &s) const = 0;
};
struct Vis5 : Vis4 {
  V name(const S &s WEAVEC_LIFETIMEBOUND) const override { return s; } // expected-error {{'name' overrides 'Vis4::name' with other bounds [weavec-safe:bad-annotation]}}
};
char p0(const Vis4 &v) {
  V x = v.name(S("tmp"));
  return x[0];
}
using Fp = V (*)(const S &, V);
V two(const S &s WEAVEC_LIFETIMEBOUND, V d) {
  return d.empty() ? V(s) : V(s).substr(1);
}
char p1() {
  Fp f = two;
  V v = f(S("tmp"), "a");
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
struct Mp {
  S own;
  V get(const S &s WEAVEC_LIFETIMEBOUND) const { return s; }
};
char p2() {
  Mp m;
  V (Mp::*f)(const S &) const = &Mp::get;
  V v = (m.*f)(S("tmp"));
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char p3() {
  Mp m;
  std::function<V(const S &)> f = [&](const S &s) { return m.get(s); };
  V v = f(S("tmp"));
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char p4() {
  Mp m;
  V v = std::invoke(&Mp::get, m, S("tmp"));
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char p5() {
  Mp m;
  auto f = std::bind_front(&Mp::get, &m);
  V v = f(S("tmp"));
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
struct Bs {
  S own;
  V get(const S &s) const { return s; }
};
struct Dr : Bs {
  using Bs::get;
};
char p6() {
  Dr m;
  V v = m.get(S("tmp"));
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
template <class T>
struct Tm {
  T own;
  V get(const T &s) const { return s; }
};
char p7() {
  Tm<S> m;
  V v = m.get(S("tmp"));
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
struct Op {
  V operator[](const S &s) const { return s; }
  operator V() const { return own; }
  S own;
  friend V operator+(const Op &a, const S &b) { return b; }
};
char p8() {
  Op m;
  V v = m[S("tmp")];
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char p9() {
  V v = Op{} + S("tmp");
  return v[0]; // expected-error {{'v' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char p10() {
  V v = Op{};
  return v[0]; // expected-error {{'v' points into a temporary 'Op', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
struct Co {
  const S &x;
};
struct Mk {
  S a;
  Co mk(const S &s) const { return {s}; }
  std::vector<V> vs(const S &s) const { return {s, a}; }
  void out(const S &s, V &o) const { o = s; } // expected-error {{'o' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
};
char p11() {
  Mk m;
  Co c = m.mk(S("tmp"));
  return c.x[0]; // expected-error {{'c' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char p12() {
  Mk m;
  auto c = m.vs(S("tmp"));
  return c[0][0]; // expected-error {{'c' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char p13() {
  Mk m;
  V v;
  m.out(S("tmp"), v);
  return v[0];
}
// A token's text is where the token's view points, however it is passed.
struct Tok {
  V text;
  int at = 0;
};
struct Stmt {
  V name;
};
struct Parser {
  Stmt parse(const Tok &t);
};
Stmt Parser::parse(const Tok &t) {
  return {t.text};
}
char t0(Parser &p) {
  S s = "a";
  std::vector<Stmt> all;
  {
    Tok t{s};
    all.push_back(p.parse(t));
  }
  return all[0].name[0];
}
char t1(Parser &p) {
  S s = "a";
  Stmt x = p.parse(Tok{s});
  s = "b";
  return x.name[0]; // expected-error {{'x' points into 's', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
struct Tow {
  S text;
  int at = 0;
};
struct Parsew {
  Stmt parse(const Tow &t);
};
Stmt Parsew::parse(const Tow &t) {
  return {t.text}; // expected-error {{what is returned points into 't.text', which the declaration of 'parse' does not show [weavec-safe:escape]}}
}
