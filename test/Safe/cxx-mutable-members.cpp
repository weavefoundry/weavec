// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 255: a const member function may change what is mutable
// in its object. Its callers' borrows into the object end. Where they cannot
// know that, because the function overrides one of a class which does not show
// it, or because others share the object, nothing may lend what it changes.

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
struct Order { int id = 0; std::string who; };
class A {
  mutable std::map<int, Order> cache_;
  mutable std::string text_;
  mutable int hits_ = 0;
  std::vector<int> all_;
public:
  std::optional<Order> load(int id) const {
    if (const auto it = cache_.find(id); it != cache_.end()) { ++hits_; return it->second; }
    cache_.emplace(id, Order{id, "x"});
    return std::nullopt;
  }
  const Order &get(int id) const { return cache_.try_emplace(id, Order{id, "x"}).first->second; }
  const std::string &text() const { if (text_.empty()) text_ = "t" + std::to_string(hits_); return text_; }
  void clear() const { cache_.clear(); }
  int bad_inside() const { const Order &o = cache_.begin()->second; cache_.clear(); return o.id; } // expected-error {{'o' points into 'cache_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  int bad_call() const { const Order &o = get(1); clear(); return o.id; } // expected-error {{'o' points into 'cache_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  int ok_call() const { const int n = get(1).id; clear(); return n; }
  void grow() const { all_[0]; }
  std::string &twin(int) { text_ += "x"; return text_; }
  const std::string &twin(int) const { return text_; }
  void each(const std::function<void(const Order &)> &f) const { for (const auto &[id, o] : cache_) f(o); }
};
int u1(const A &a) { const Order &o = a.get(1); a.clear(); return o.id; } // expected-error {{'o' points into 'a.cache_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int u2(const A &a) { const Order &o = a.get(1); a.load(2); return o.id; }
int u3(const A &a) { const int n = a.get(1).id; a.load(2); return n; }
void u4(const A &a) { a.each([&a](const Order &) { a.clear(); }); } // expected-error {{the lambda may change 'a', which is passed with it [weavec-safe:call-alias]}}
void drop(const A &a) { a.clear(); }
int u5(const A &a) { const Order &o = a.get(1); drop(a); return o.id; } // expected-error {{'o' was taken from 'a' before the call to 'drop', which may change what 'a' owns [weavec-safe:stale-borrow]}}
int u6() { const A a; const Order &o = a.get(1); drop(a); return o.id; } // expected-error {{'o' was taken from 'a' before the call to 'drop', which may change what 'a' owns [weavec-safe:stale-borrow]}}
int u7(const std::vector<A> &v) { const Order &o = v[0].get(1); drop(v[0]); return o.id; } // expected-error {{'o' was taken from 'v' before the call to 'drop', which may change what 'v' owns [weavec-safe:stale-borrow]}}
int u8(const std::unique_ptr<A> &p) { const Order &o = p->get(1); p->clear(); return o.id; } // expected-error {{'o' points into 'p', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int u9(const std::shared_ptr<const A> &p) { const Order &o = p->get(1); p->clear(); return o.id; } // expected-error {{'p' is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}} expected-error {{'o' points into 'p', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct H { A a; const Order &get() const { return a.get(1); } void touch() const { a.clear(); } int bad() const { const Order &o = get(); touch(); return o.id; } }; // expected-error {{'o' points into 'a', which 'touch' may have changed [weavec-safe:stale-borrow]}}
int uA(const H &h) { const Order &o = h.get(); h.touch(); return o.id; } // expected-error {{'o' points into 'h.a', which 'touch' may have changed [weavec-safe:stale-borrow]}}
int uB(const H &h) { const Order &o = h.get(); h.a.clear(); return o.id; } // expected-error {{'o' points into 'h.a', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void uC(const A &a, const Order &o) { a.clear(); (void)o.id; }
void uD(const A &a) { uC(a, a.get(1)); } // expected-error {{'a.get(1)' points into 'a', which 'uC' may change [weavec-safe:call-alias]}}
int uE(const A &a) { std::string_view s = a.text(); a.load(1); return s.size(); }
int uF(const A &a) { const Order *o = &a.get(1); auto f = [&a] { a.clear(); }; f(); return o->id; } // expected-error {{'o' was taken from 'a' before the call of 'f', which changes 'a' [weavec-safe:stale-borrow]}}
int uG(const A &a) { const Order *o = &a.get(1); std::function<void()> f = [&a] { a.clear(); }; f(); return o->id; } // expected-error {{'o' was taken from 'a' before the call of 'f', which changes 'a' [weavec-safe:stale-borrow]}}
int uH(const A &a) { int n = 0; a.each([&](const Order &o) { n += o.id; }); return n; }
struct S { virtual ~S() = default; virtual const Order &peek() const = 0; virtual int load(int id) const = 0; };
class B final : public S {
  mutable std::map<int, Order> cache_;
  Order one_;
  A a_;
  H h_;
public:
  const Order &peek() const override { return cache_.begin()->second; }
  int load(int id) const override {
    cache_.emplace(id, Order{id, "x"}); // adding to a map moves nothing
    fill(); // expected-error {{'this' may change here, which the class whose 'const' function this one overrides does not show [weavec-safe:owner-path]}}
    a_.clear(); // expected-error {{'this->a_' may change here, which the class whose 'const' function this one overrides does not show [weavec-safe:owner-path]}}
    h_.touch(); // expected-error {{'this->h_' may change here, which the class whose 'const' function this one overrides does not show [weavec-safe:owner-path]}}
    drop(a_); // expected-error {{'this->a_' may change here, which the class whose 'const' function this one overrides does not show [weavec-safe:owner-path]}}
    ok();
    return 0;
  }
  void fill() const { cache_.clear(); }
  int ok() const { return one_.id; }
};
int uI(const S &s) { const Order &o = s.peek(); s.load(1); return o.id; }
struct L : A { int two() const { const Order &o = get(1); clear(); return o.id; } }; // expected-error {{'o' points into 'cache_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int uL(A &a) { const std::string &t = a.text(); a.twin(1); return t.size(); } // the string itself stays
struct M : S, A { const Order &peek() const override { return get(1); } int load(int) const override { clear(); return 0; } }; // expected-error {{'this' may change here, which the class whose 'const' function this one overrides does not show [weavec-safe:owner-path]}}
class C1 final : public S { // memoizes: adding to a map moves nothing
  mutable std::map<int, Order> cache_;
  mutable std::vector<int> order_;
  std::string name_;
public:
  const Order &peek() const override { return cache_.try_emplace(1, Order{1, "x"}).first->second; }
  int load(int id) const override { cache_.emplace(id, Order{id, "x"}); return 0; }
  const std::string &name() const { return name_; }
};
class C2 final : public S {
  mutable std::vector<Order> cache_;
public:
  const Order &peek() const override { cache_.push_back({1, "x"}); return cache_.back(); } // expected-error {{'this->cache_' may change here, which the class whose 'const' function this one overrides does not show [weavec-safe:owner-path]}}
  int load(int id) const override { cache_.emplace_back(id, "x"); return 0; } // expected-error {{'this->cache_' may change here, which the class whose 'const' function this one overrides does not show [weavec-safe:owner-path]}}
};
struct T { virtual ~T() = default; virtual int load(int id) const = 0; virtual bool has(std::string_view name) const = 0; };
class D1 final : public T {
  mutable std::vector<Order> cache_;
  std::string name_;
  A a_;
public:
  int load(int id) const override { cache_.emplace_back(id, "x"); a_.clear(); drop(a_); return 0; }
  bool has(std::string_view name) const override { cache_.clear(); return name == name_; }
  const std::string &name() const { return name_; }
};
class D2 : public T {
protected:
  mutable std::vector<Order> cache_;
public:
  int load(int id) const override { cache_.emplace_back(id, "x"); return 0; } // expected-error {{'this->cache_' may change here, which the class whose 'const' function this one overrides does not show [weavec-safe:owner-path]}}
  bool has(std::string_view name) const override { return name.empty(); }
};
class D3 : public T {
  mutable std::vector<Order> cache_;
public:
  int load(int id) const override { cache_.emplace_back(id, "x"); return 0; } // expected-error {{'this->cache_' may change here, which the class whose 'const' function this one overrides does not show [weavec-safe:owner-path]}}
  bool has(std::string_view name) const override { return name.empty(); }
  void each(const std::function<void(const Order &)> &f) const { for (const Order &o : cache_) f(o); }
};
class D4 : public T {
  mutable std::vector<Order> cache_;
public:
  int load(int id) const override { cache_.emplace_back(id, "x"); return 0; } // expected-error {{'this->cache_' may change here, which the class whose 'const' function this one overrides does not show [weavec-safe:owner-path]}}
  bool has(std::string_view name) const override { return name.empty(); }
  void find(const Order *&out) const { out = &cache_.front(); }
};
int s1(const std::shared_ptr<const A> &p, const std::shared_ptr<const A> &q) { const Order &o = p->get(1); q->clear(); return o.id; } // expected-error {{'q' is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
struct K { const A *a; const A *b; int f() const { const Order &o = a->get(1); b->clear(); return o.id; } }; // expected-error {{'this->b' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
struct K2 { const D1 *a; int f() const { return a->load(1); } };
int s2(const std::shared_ptr<const D1> &p) { return p->load(1); }
// Which member it changes, its body says.
namespace members {
struct T {
  std::map<std::string, std::string> cells_;
  mutable std::map<std::string, std::string> rendered_;
  mutable std::vector<std::string> log_;
  mutable std::vector<int> nums_;
  std::vector<int> fixed_;
  const std::string &render(const std::string &k) const {
    auto [it, fresh] = rendered_.try_emplace(k);
    if (fresh) { log_.push_back("render " + k); it->second = "x"; }
    return it->second;
  }
  void forget() const { rendered_.clear(); }
  void note() const { log_.push_back("x"); }
  void count() const { nums_.push_back(1); }
  const std::vector<std::string> &log() const { return log_; }
  const std::vector<int> &fixed() const { return fixed_; }
  const std::vector<int> &nums() const { return nums_; }
  virtual void any() const { count(); }
};
std::size_t a(const T &t) { const std::string &x = t.render("a"); t.render("b"); return x.size(); }
std::size_t b(const T &t) { const std::string &x = t.render("a"); t.forget(); return x.size(); } // expected-error {{'x' points into 't.rendered_', which 'forget' may have changed [weavec-safe:stale-borrow]}}
char c(const T &t) { const char &x = t.render("a")[0]; t.render("b"); return x; } // expected-error {{'x' points into 't.rendered_', which 'render' may have changed [weavec-safe:stale-borrow]}}
std::size_t d(const T &t) { const std::string &x = t.log()[0]; t.render("b"); return x.size(); } // expected-error {{'x' points into 't.log_', which 'render' may have changed [weavec-safe:stale-borrow]}}
std::size_t e(const T &t) { const std::string &x = t.log()[0]; t.note(); return x.size(); } // expected-error {{'x' points into 't.log_', which 'note' may have changed [weavec-safe:stale-borrow]}}
std::size_t f(const T &t) { const std::string &x = t.log()[0]; t.count(); return x.size(); }
int g(const T &t) { const int &x = t.nums()[0]; t.count(); return x; } // expected-error {{'x' points into 't.nums_', which 'count' may have changed [weavec-safe:stale-borrow]}}
int h(const T &t) { const int &x = t.fixed()[0]; t.count(); t.note(); t.forget(); return x; }
int i(const T &t) { const int &x = t.nums()[0]; t.any(); return x; } // expected-error {{'x' points into 't', which 'any' may have changed [weavec-safe:stale-borrow]}}
int j(const T &t) { const int &x = t.fixed()[0]; t.any(); return x; } // expected-error {{'x' points into 't', which 'any' may have changed [weavec-safe:stale-borrow]}}
int k(const T &t) { int n = 0; for (int x : t.fixed()) { t.count(); n += x; } return n; }
int l(const T &t) { int n = 0; for (int x : t.nums()) { t.count(); n += x; } return n; } // expected-error {{the loop over 't.nums()' continues after 'count' may have changed 't.nums_' [weavec-safe:stale-borrow]}}
}
