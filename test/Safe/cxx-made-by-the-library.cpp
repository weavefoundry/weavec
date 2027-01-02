// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 257: the constructor of the program's class that a
// template of the library runs is read. An argument that it copies is not
// borrowed, and a temporary that the library makes for it is not kept.
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <weavec.h>
struct View {
  std::string_view t;
  int n;
  View(const std::string &s, int n) : t(s), n(n) {}
  int f() const { return static_cast<int>(t.size()) + n; }
};
struct Ptr {
  const std::string *t;
  Ptr(const std::string &WEAVEC_ESCAPES s) : t(&s) {}
  int f() const { return static_cast<int>(t->size()); }
};
struct Late {
  std::string_view t;
  Late(const std::string &s) { t = s; }
  int f() const { return static_cast<int>(t.size()); }
};
struct Part {
  std::string_view t;
  Part(const std::pair<std::string, int> &s) : t(s.first) {}
  int f() const { return static_cast<int>(t.size()); }
};
struct Base {
  const std::string &r;
  Base(const std::string &r) : r(r) {}
  int f() const { return static_cast<int>(r.size()); }
};
struct Derived : Base {
  int k;
  Derived(const std::string &r, int k) : Base(r), k(k) {}
};
struct Heir : Base {
  using Base::Base;
};
struct Dele {
  const std::string &r;
  int k;
  Dele(const std::string &r, int k) : r(r), k(k) {}
  Dele(const std::string &r) : Dele(r, 1) {}
  int f() const { return static_cast<int>(r.size()); }
};
struct Num {
  const long &n;
  Num(const long &n) : n(n) {}
  int f() const { return static_cast<int>(n); }
};
struct Copy {
  std::string s;
  std::size_t n;
  std::vector<std::string> all;
  Copy(const std::string &s) : s(s), n(s.size()), all{s} {}
  int f() const { return static_cast<int>(s.size()); }
};
struct Canon {
  std::string_view t;
  Canon(const std::string &s) : t(look(s)) {}
  static std::string_view look(const std::string &) { return "x"; }
  int f() const { return static_cast<int>(t.size()); }
};
int b1() {
  // expected-error@+1 {{the new 'View' would refer to a temporary 'std::string' that 'make_unique' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto a = std::make_unique<View>("a text", 4);
  return a->f();
}
int b2() {
  // expected-error@+1 {{the new 'Ptr' would refer to a temporary 'std::string' that 'make_unique' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto a = std::make_unique<Ptr>("a text");
  return a->f();
}
int b3() {
  // expected-error@+1 {{the new 'Late' would refer to a temporary 'std::string' that 'make_unique' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto a = std::make_unique<Late>("a text");
  return a->f();
}
int b4() {
  // expected-error@+1 {{the new 'Derived' would refer to a temporary 'std::string' that 'make_unique' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto a = std::make_unique<Derived>("a text", 4);
  return a->f();
}
int b41() {
  // expected-error@+1 {{the new 'Heir' would refer to a temporary 'std::string' that 'make_unique' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto a = std::make_unique<Heir>("a text");
  return a->f();
}
int b42() {
  std::string s = "x";
  Heir a(s);
  s += "x";
  return a.f();
}
int b5() {
  // expected-error@+1 {{the new 'Dele' would refer to a temporary 'std::string' that 'make_unique' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto a = std::make_unique<Dele>("a text");
  return a->f();
}
int b6(int k) {
  // expected-error@+1 {{the new 'Num' would refer to a temporary 'long' that 'make_unique' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto a = std::make_unique<Num>(k);
  return a->f();
}
int b7() {
  std::list<View> v;
  // expected-error@+1 {{the new 'View' would refer to a temporary 'std::string' that 'emplace_front' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  v.emplace_front("x", 4);
  return v.front().f();
}
int b8() {
  std::map<int, View> v;
  // expected-error@+1 {{the new 'View' would refer to a temporary 'std::string' that 'try_emplace' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  v.try_emplace(3, "x", 4);
  return v.at(3).f();
}
int b9() {
  std::map<int, Ptr> v;
  // expected-error@+1 {{the new 'Ptr' would refer to a temporary 'std::string' that 'emplace' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  v.emplace(3, "x");
  return v.at(3).f();
}
int b10() {
  std::vector<View> v;
  // expected-error@+1 {{the new 'View' would refer to a temporary 'std::string' that 'emplace' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  v.emplace(v.begin(), "x", 4);
  return v[0].f();
}
int b11() {
  std::variant<int, View> v;
  // expected-error@+1 {{the new 'View' would refer to a temporary 'std::string' that 'emplace' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  v.emplace<View>("x", 4);
  return std::get<View>(v).f();
}
int b12() {
  // expected-error@+1 {{the new 'View' would refer to a temporary 'std::string' that 'variant' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  std::variant<int, View> v(std::in_place_type<View>, "x", 4);
  return std::get<View>(v).f();
}
int b13() {
  // expected-error@+1 {{the new 'View' would refer to a temporary 'std::string' that 'make_optional' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto v = std::make_optional<View>("x", 4);
  return v->f();
}
int b14() {
  // expected-error@+1 {{the new 'Part' would refer to a temporary 'std::pair<std::string, int>' that 'make_unique' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto a = std::make_unique<Part>(std::pair<const char *, int>("x", 4));
  return a->f();
}
int g1() {
  auto a = std::make_unique<Copy>("a text");
  return a->f();
}
int g2() {
  auto a = std::make_unique<Canon>("a text");
  return a->f();
}
int g3() {
  const std::string s = "x";
  auto a = std::make_unique<View>(s, 4);
  return a->f();
}
int g4() {
  const std::string s = "x";
  std::map<int, View> v;
  v.try_emplace(3, s, 4);
  return v.at(3).f();
}
int g5() {
  const long s = 3;
  auto a = std::make_unique<Num>(s);
  return a->f();
}
int g6(const std::vector<std::string> &names) {
  std::vector<View> v;
  for (const auto &n : names)
    v.emplace_back(n, 1);
  return v[0].f();
}
int g7() {
  std::vector<Copy> v;
  v.emplace_back("x");
  v.emplace_back(std::string("y"));
  return v[0].f();
}
namespace apart {
struct N {
  std::string name;
  const std::string &parent;
  N(const std::string &name, const std::string &parent)
      : name(name), parent(parent) {}
};
int g1() {
  std::string p;
  N n("x", p);
  return static_cast<int>(n.parent.size());
}
int g2() {
  std::string p;
  auto n = std::make_unique<N>(std::string("x"), p);
  return static_cast<int>(n->parent.size());
}
int b1() {
  std::string p;
  auto n = std::make_unique<N>(p, std::string("x"));
  // expected-error@+1 {{'n' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return static_cast<int>(n->parent.size());
}
int b2() {
  std::string p;
  N n(p, std::string("x"));
  // expected-error@+1 {{'n' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return static_cast<int>(n.parent.size());
}
int g3() {
  std::string p;
  auto n = std::make_unique<N>("x", p);
  return static_cast<int>(n->parent.size());
}
int b3() {
  std::string p;
  // expected-error@+1 {{the new 'N' would refer to a temporary 'std::string' that 'make_unique' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto n = std::make_unique<N>(p, "x");
  return static_cast<int>(n->parent.size());
}
int g4() {
  std::string p;
  std::vector<N> v;
  v.emplace_back("x", p);
  return static_cast<int>(v[0].parent.size());
}
int g5() {
  std::string p;
  std::vector<N> v;
  v.emplace_back(std::string("x"), p);
  return static_cast<int>(v[0].parent.size());
}
int b5() {
  std::string p;
  std::vector<N> v;
  v.emplace_back(p, std::string("x"));
  // expected-error@+1 {{'v' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return static_cast<int>(v[0].parent.size());
}
struct V {
  std::string_view t;
  explicit V(std::string_view t) : t(t) {}
};
int g6() {
  std::vector<V> v;
  v.emplace_back("x");
  return static_cast<int>(v[0].t.size());
}
int b6() {
  std::vector<V> v;
  v.emplace_back(std::string("x"));
  // expected-error@+1 {{'v' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return static_cast<int>(v[0].t.size());
}
} // namespace apart
namespace passed {
struct A1 {
  const std::string &r;
  int k;
  A1(const std::string &r, int k) : r(r), k(k) {}
  int f() const { return static_cast<int>(r.size()) + k; }
};
int b1() {
  // expected-error@+1 {{the new 'A1' would refer to a temporary 'std::string' that 'make_shared' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto a = std::make_shared<A1>("a text", 4);
  return a->f();
}
int b2() {
  // expected-error@+1 {{the new 'A1' would refer to a temporary 'std::string' that 'make_unique' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  auto a = std::make_unique<A1>("a text", 4);
  return a->f();
}
int b3() {
  std::vector<A1> v;
  // expected-error@+1 {{the new 'A1' would refer to a temporary 'std::string' that 'emplace_back' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  v.emplace_back("a text", 4);
  return v[0].f();
}
int b4() {
  std::optional<A1> v;
  // expected-error@+1 {{the new 'A1' would refer to a temporary 'std::string' that 'emplace' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  v.emplace("a text", 4);
  return v->f();
}
int b5() {
  // expected-error@+1 {{the new 'A1' would refer to a temporary 'std::string' that 'optional' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  std::optional<A1> v(std::in_place, "a text", 4);
  return v->f();
}
int b6() {
  A1 a("a text", 4);
  // expected-error@+1 {{'a' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return a.f();
}
template <class T, class... A> std::unique_ptr<T> made(A &&...args) {
  // expected-error@+1 {{the new 'A1' would refer to a temporary 'std::string' that 'make_unique' makes of this, which is gone when the call returns [weavec-safe:escape]}}
  return std::make_unique<T>(std::forward<A>(args)...);
}
int b7() {
  auto a = made<A1>("a text", 4);
  return a->f();
}
int g1() {
  std::string s;
  auto a = made<A1>(s, 4);
  return a->f();
}
} // namespace passed
