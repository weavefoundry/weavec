// RFC 0053 amendment 126: a view that a function keeps in a polymorphic object,
// whose class no caller sees, is one that the parameter says it keeps.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
struct Function {
  virtual ~Function() = default;
  virtual int call() const = 0;
};
using P = std::shared_ptr<const Function>;
struct Num : Function {
  int x;
  explicit Num(int x) : x(x) {}
  int call() const override { return x; }
};
struct Ref : Function {
  const int &x;
  explicit Ref(const int &x WEAVEC_LIFETIMEBOUND) : x(x) {}
  int call() const override { return x; }
};
struct Sub : Function {
  std::span<const P> a;
  explicit Sub(std::span<const P> a) : a(a) {}
  int call() const override { return a[0]->call(); }
};
struct Name : Function {
  std::string_view a;
  explicit Name(std::string_view a) : a(a) {}
  int call() const override { return a[0]; }
};
struct M {
  P p;
  void set(std::span<const P> a);
  void name(std::string_view s);
  void name2(std::string_view s) { p = std::make_shared<Name>(s); } // expected-error {{'this->p' would keep a borrow of the parameter 's', which its type does not show [weavec-safe:escape]}}
  void set2(std::span<const P> a) { p = std::make_shared<Sub>(a); } // expected-error {{'this->p' would keep a borrow of the parameter 'a', which its type does not show [weavec-safe:escape]}}
};
void M::set(std::span<const P> a) {
  p = std::make_shared<Sub>(a); // expected-error {{'this->p' would keep a borrow of the parameter 'a', which its type does not show [weavec-safe:escape]}}
}
void M::name(std::string_view s) {
  p = std::make_shared<Name>(s); // expected-error {{'this->p' would keep a borrow of the parameter 's', which its type does not show [weavec-safe:escape]}}
}
struct E1 {
  P p;
  explicit E1(std::string_view s);
};
E1::E1(std::string_view s) : p(std::make_shared<Name>(s)) {} // expected-error {{'p' would keep a borrow of the parameter 's', which its type does not show [weavec-safe:escape]}}
void out(P &p, std::string_view s) {
  p = std::make_shared<Name>(s); // expected-error {{'p' would keep a borrow of the parameter 's', which its type does not show [weavec-safe:escape]}}
}
void outs(std::vector<P> &p, std::string_view s) {
  p.push_back(std::make_shared<Name>(s)); // expected-error {{'p' would keep a borrow of the parameter 's', which its type does not show [weavec-safe:escape]}}
}
P ret(std::string_view s) {
  return std::make_shared<Name>(s); // expected-error {{what is returned holds a borrow of 's', which its type 'P' does not show [weavec-safe:escape]}}
}
void outr(P &p, const int &x) {
  p = std::make_shared<Ref>(x); // expected-error {{'p' would keep a borrow of the parameter 'x', which is lent for the call only [weavec-safe:escape]}}
}
void outrs(std::vector<P> &p, const int &x) {
  p.push_back(std::make_shared<Ref>(x)); // expected-error {{'p' would keep a borrow of the parameter 'x', which is lent for the call only [weavec-safe:escape]}}
}
void outt(std::vector<P> &p, const std::string &x) {
  p.push_back(std::make_shared<Name>(x)); // expected-error {{'p' would keep a borrow of the parameter 'x', which is lent for the call only [weavec-safe:escape]}}
}
struct R {
  P p;
  std::vector<P> v;
  void set(const int &x) { p = std::make_shared<Ref>(x); } // expected-error {{'this->p' would keep a borrow of the parameter 'x', which is lent for the call only [weavec-safe:escape]}}
  void add(const int &x) { v.push_back(std::make_shared<Ref>(x)); } // expected-error {{'this->v' would keep a borrow of the parameter 'x', which is lent for the call only [weavec-safe:escape]}}
  void addt(const std::string &x) { v.push_back(std::make_shared<Name>(x)); } // expected-error {{'this->v' would keep a borrow of the parameter 'x', which is lent for the call only [weavec-safe:escape]}}
  explicit R(const int &x) : p(std::make_shared<Ref>(x)) {} // expected-error {{'p' would keep a borrow of the parameter 'x', which the type of the object does not show [weavec-safe:escape]}}
};
void member(R &r, std::string_view s) {
  r.p = std::make_shared<Name>(s); // expected-error {{'r.p' would keep a borrow of the parameter 's', which its type does not show [weavec-safe:escape]}}
}
void memberv(R &r, std::string_view s) {
  r.v.push_back(std::make_shared<Name>(s)); // expected-error {{'r.v' would keep a borrow of the parameter 's', which its type does not show [weavec-safe:escape]}}
}
void slot(std::vector<R> &r, std::string_view s) {
  r[0].p = std::make_shared<Name>(s); // expected-error {{'r[0].p' would keep a borrow of the parameter 's', which its type does not show [weavec-safe:escape]}}
}
struct Ok {
  P p;
  std::vector<P> v;
  void name(std::string_view WEAVEC_ESCAPES s) {
    p = std::make_shared<Name>(s);
  }
  explicit Ok(std::string_view s WEAVEC_LIFETIMEBOUND)
      : p(std::make_shared<Name>(s)) {}
};
void okout(P &p, std::string_view WEAVEC_ESCAPES s) {
  p = std::make_shared<Name>(s);
}
P n11(std::span<const P> a) {
  return std::make_shared<Sub>(a); // expected-error {{what is returned holds a borrow of 'a', which its type 'P' does not show [weavec-safe:escape]}}
}
P n12(const std::vector<P> &a) {
  return std::make_shared<Sub>(a); // expected-error {{what is returned holds a borrow of 'a', which its type 'P' does not show [weavec-safe:escape]}}
}
struct Env {
  P p;
  explicit Env(std::span<const P> a) : p(std::make_shared<Sub>(a)) {} // expected-error {{'p' would keep a borrow of the parameter 'a', which its type does not show [weavec-safe:escape]}}
};
struct Env2 {
  P p;
  void set(std::span<const P> a) { p = std::make_shared<Sub>(a); } // expected-error {{'this->p' would keep a borrow of the parameter 'a', which its type does not show [weavec-safe:escape]}}
};
struct Env3 {
  std::vector<P> p;
  explicit Env3(std::span<const P> a) : p(a.begin(), a.end()) {}
};

// The callers.
struct Kept {
  P p;
  void name(std::string_view WEAVEC_ESCAPES s);
  explicit Kept(std::string_view s WEAVEC_LIFETIMEBOUND);
};
void keeps(P &p, std::string_view WEAVEC_ESCAPES s);
int u1() {
  std::string a = "a";
  Kept m(a);
  {
    std::string s = "x";
    m.name(s);
  }
  return m.p->call(); // expected-error {{'m' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int u2() {
  std::unique_ptr<Kept> m;
  {
    std::string s = "x";
    m = std::make_unique<Kept>(s);
  }
  return m->p->call(); // expected-error {{'m' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int u3() {
  P m;
  {
    std::string s = "x";
    keeps(m, s); // expected-error {{a borrow of 's' is stored in what 'keeps' keeps, which outlives it [weavec-safe:escape]}}
  }
  return m->call(); // expected-error {{'m' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
