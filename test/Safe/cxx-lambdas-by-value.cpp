// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 235: a lambda that a function template takes by value and
// only calls is not kept by an object that may hold views; one that it stores,
// by whatever way, is.
#include <functional>
#include <list>
#include <map>
#include <string>
#include <string_view>
#include <vector>
#include <utility>
#include <weavec.h>
struct Order { int id, price, quantity; };
class E {
public:
  void a1(Order order) { m1(order, [&](int p) { return p <= order.price; }); } // expected-error {{the lambda is kept by what 'm1' keeps and captures 'order' by reference [weavec-safe:escape]}}
  void a2(Order order) { m2(order, [&](int p) { return p <= order.price; }); } // expected-error {{the lambda is kept by what 'm2' keeps and captures 'order' by reference [weavec-safe:escape]}}
  void a3(Order order) { m3(order, [&](int p) { return p <= order.price; }); } // expected-error {{the lambda is kept by what 'm3' keeps and captures 'order' by reference [weavec-safe:escape]}}
  void a4(Order order) { m4(order, [&](int p) { return p <= order.price; }); } // expected-error {{the lambda is kept by what 'm4' keeps and captures 'order' by reference [weavec-safe:escape]}}
  void a5(Order order) { m5(order, [&](int p) { return p <= order.price; }); }
  void a6(Order order) { m6(order, [&](int p) { return p <= order.price; }); } // expected-error {{the lambda is kept by what 'm6' keeps and captures 'order' by reference [weavec-safe:escape]}}
  void a7(Order order) { m7(order, [&](int p) { return p <= order.price; }); } // expected-error {{the lambda is kept by what 'm7' keeps and captures 'order' by reference [weavec-safe:escape]}}
  void a8(Order order) { m8(order, [&](int p) { return p <= order.price; }); } // expected-error {{the lambda is kept by what 'm8' keeps and captures 'order' by reference [weavec-safe:escape]}}
private:
  template <typename C> void m1(Order &, C c) { l_.push_back(c); }
  template <typename C> void m2(Order &, C c) { l_.push_back(std::move(c)); }
  template <typename C> void m3(Order &o, C c) { m2(o, std::move(c)); }
  template <typename C> void m4(Order &, C c) { l_[0] = [c](int p) { return c(p); }; }
  template <typename C> void m5(Order &o, C c) { std::vector<C> w{c}; if (w[0](1)) o.price = 0; }
  template <typename C> void m6(Order &, C c) { std::function<bool(int)> f = c; l_.push_back(f); }
  template <typename C> void m7(Order &, C c) { std::pair<int, std::function<bool(int)>> f{1, c}; p_ = f; }
  template <typename C> void m8(Order &, C c) { auto d = c; std::function<bool(int)> f = std::move(d); std::swap(l_[0], f); }
  std::vector<std::function<bool(int)>> l_;
  std::pair<int, std::function<bool(int)>> p_;
  std::list<int> all_;
  std::map<int, std::list<int>::iterator> where_;
};
class V {
public:
  void count(std::string_view s) { n_ += s.size(); }
  void keep(std::string_view s) { v_.push_back(s); }
  void keep2(std::string_view s) { v_[0] = s.substr(1); }
  void keep3(std::string_view s) { keep(s); }
  std::size_t n() const { return v_.size() + n_; }
private:
  std::vector<std::string_view> v_;
  std::size_t n_ = 0;
};
std::size_t v1() { V v; { std::string t = "abc"; v.count(t); } return v.n(); }
std::size_t v2() { V v; { std::string t = "abc"; v.keep(t); } return v.n(); } // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
std::size_t v3() { V v; { std::string t = "abc"; v.keep2(t); } return v.n(); } // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
std::size_t v4() { V v; { std::string t = "abc"; v.keep3(t); } return v.n(); } // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
struct W { V v; void a(int n) { std::string t(n, 'x'); v.count(t); } };
struct X { V v; void a(int n) { std::string t(n, 'x'); v.keep(t); } }; // expected-error {{a borrow of 't' is stored in 'this->v', which outlives it [weavec-safe:escape]}}
