// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 160: a member function that is not virtual, called on an
// object of a class that others may derive from, keeps a view only where its
// own class has a place for one, and its body is held to that.
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
struct D { virtual ~D() = default; virtual void keep(std::string_view WEAVEC_ESCAPES t) = 0; virtual void put(std::string_view t) = 0;
  void sync(std::string_view t);
  void sync3(std::string_view t); void sync4(std::string_view WEAVEC_ESCAPES t); };
struct E : D { std::string_view v; void keep(std::string_view WEAVEC_ESCAPES t) override { v = t; } void put(std::string_view) override {} };
void D::sync(std::string_view t) { keep(t); } // expected-error {{a borrow of the parameter 't' is stored in what 'keep' keeps, and the class of the object does not show it [weavec-safe:escape]}}
struct F : D { std::unique_ptr<D> d; void sync2(std::string_view t); void put2(std::string_view t); };
void F::sync2(std::string_view t) { d->keep(t); } // expected-error {{a borrow of the parameter 't' is stored in what 'keep' keeps, and the class of the object does not show it [weavec-safe:escape]}}
void F::put2(std::string_view t) { d->put(t); put(t); }
struct G { virtual ~G() = default; std::string_view v; void set(std::string_view t); void set2(std::string_view t); };
struct H : G { void set2h(std::string_view t); int n = 0; };
void run(const std::string &s, D &d, F &f, G &g, H &h) {
  d.sync3(s);
  d.sync4(s); // expected-error {{what 'sync4' keeps would keep a borrow of 's', which the same object owns and callers do not see kept [weavec-safe:escape]}}
  d.put(s);
  f.put2(s);
  g.set2(s); // expected-error {{'g' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
  h.set2h(s); // expected-error {{'h' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
  h.set2(s); // expected-error {{'h' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
}
struct I { virtual ~I() = default; std::vector<std::unique_ptr<I>> kids; void set(std::string_view t); };
struct J { virtual ~J() = default; std::vector<G *> kids; void set(std::string_view t); };
struct K { virtual ~K() = default; std::vector<std::unique_ptr<G>> kids; void set(std::string_view t); };
void run2(const std::string &s, I &i, J &j, K &k) {
  i.set(s);
  j.set(s); // expected-error {{'j' would keep a borrow of the parameter 's', which its type does not show [weavec-safe:escape]}}
  k.set(s); // expected-error {{'k' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
}
void go() { E e; std::string_view x; { std::string s = "a"; e.sync3(s); } }
std::size_t go2() { E e; { std::string s = "a"; e.sync4(s); } return e.v.size(); } // expected-error {{'e' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
