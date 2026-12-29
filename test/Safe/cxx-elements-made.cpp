// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 182: what an element that a container makes from its
// arguments keeps of each: a reference to a number, and a view beside a callable.
#include <any>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>
#include <weavec.h>
#include <weavec/cell.h>

using F = std::function<void()>;
struct Ref { int &id; Ref(int &i WEAVEC_LIFETIMEBOUND) : id(i) {} };
void refs_a(std::vector<Ref> &all) { int n = 3; all.emplace_back(n); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void refs_a2(std::vector<Ref> &all) { int n = 3; all.push_back(n); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void refs_a3(std::optional<Ref> &all) { int n = 3; all.emplace(n); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void refs_a4(std::map<int, Ref> &all) { int n = 3; all.emplace(1, n); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void refs_a5(std::map<int, Ref> &all) { int n = 3; all.try_emplace(1, n); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
struct P { const int *id; explicit P(const int &i WEAVEC_LIFETIMEBOUND) : id(&i) {} };
void refs_b(std::vector<P> &all) { int n = 3; all.emplace_back(n); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
struct A { const int &id; };
void refs_c(std::vector<A> &all) { int n = 3; all.emplace_back(n); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
struct V { std::string_view s; int k; };
void refs_d(std::vector<V> &all) { std::string n = "x"; all.emplace_back(n, 3); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void refs_e(std::vector<V> &all) { int n = 3; all.emplace_back("abc", n); }
struct VF { std::string_view s; F f; };
void refs_f(std::vector<VF> &all) { std::string n = "x"; all.emplace_back(n, F{}); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
struct VC { std::string_view s; F f; VC(const std::string &t WEAVEC_LIFETIMEBOUND, F g) : s(t), f(std::move(g)) {} };
void refs_g(std::vector<VC> &all) { std::string n = "x"; all.emplace_back(n, F{}); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
struct RF { int &id; F f; RF(int &i WEAVEC_LIFETIMEBOUND, F g) : id(i), f(std::move(g)) {} };
void refs_h(std::vector<RF> &all) { int n = 3; all.emplace_back(n, F{}); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
struct AF { const int &id; F f; };
void refs_i(std::vector<AF> &all) { int n = 3; all.emplace_back(n, F{}); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void refs_j(std::vector<std::pair<const int &, int>> &all) { int n = 3; all.emplace_back(n, 1); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void refs_k(std::vector<std::reference_wrapper<int>> &all) { int n = 3; all.emplace_back(n); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void refs_l(std::vector<std::pair<std::reference_wrapper<int>, F>> &all) { int n = 3; all.emplace_back(n, F{}); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
struct Own { int id; std::string s; F f; Own(const int &i, const std::string &t, F g) : id(i), s(t), f(std::move(g)) {} };
void refs_m(std::vector<Own> &all) { int n = 3; std::string t; all.emplace_back(n, t, F{}); }
int refs_n2() { std::vector<A> v; { int n = 3; v.emplace_back(n); } return v[0].id; } // expected-error {{'v' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
int refs_n3() { std::vector<AF> v; { int n = 3; v.emplace_back(n, F{}); } return v[0].id; } // expected-error {{'v' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
int refs_n4() { std::vector<RF> v; { int n = 3; v.emplace_back(n, F{}); } return v[0].id; } // expected-error {{'v' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}

// A view beside a callable.
using sv = std::string_view;
void beside_h2(std::vector<std::pair<sv, F>> &all, F f) { std::string n = "x"; all.emplace_back(n, std::move(f)); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void beside_h4(std::map<sv, F> &all, F f) { std::string n = "x"; all.emplace(n, std::move(f)); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void beside_h5(std::map<sv, F> &all, F f) { std::string n = "x"; all[n] = std::move(f); } // expected-error {{'n' is kept by 'all' and holds a borrow of 'n' [weavec-safe:escape]}}
std::size_t beside_h15(F f) { std::vector<std::pair<sv, F>> v; { std::string n = "x"; v.emplace_back(n, std::move(f)); } return v[0].first.size(); } // expected-error {{'v' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
std::size_t beside_h16(F f) { std::map<sv, F> v; { std::string n = "x"; v.emplace(n, std::move(f)); } return v.begin()->first.size(); } // expected-error {{'v' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void beside_e7(std::map<int, std::pair<sv, F>> &all, F f) { std::string n = "x"; all.try_emplace(1, n, f); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}

class Reg { std::map<std::string_view, F> all_; std::vector<std::string_view> names_;
public:
  void add(std::string_view n, F f) { all_.emplace(n, std::move(f)); names_.push_back(n); }
  void add2(std::string_view n, F f) { names_.push_back(n); all_[n] = std::move(f); }
  std::size_t size() const { return all_.size(); }
  void run(std::string_view n) { if (auto it = all_.find(n); it != all_.end()) it->second(); }
};
void reg_a(Reg &r) { std::string s = "x"; r.add(s, [] {}); } // expected-error {{a borrow of 's' is stored in 'r', which outlives it [weavec-safe:escape]}}
void reg_b(Reg &r) { std::string s = "x"; r.add2(s, [] {}); } // expected-error {{a borrow of 's' is stored in 'r', which outlives it [weavec-safe:escape]}}
void reg_c(Reg &r) { r.add("x", [] {}); r.run("x"); }
std::size_t reg_d() { Reg r; { std::string s = "x"; r.add(s, [] {}); } r.run("x"); return r.size(); } // expected-error {{'r' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
class Ui { struct B { int id; std::string label; F f; }; std::vector<B> all_; int next_ = 0;
public:
  int button(std::string label, F f) { all_.push_back({++next_, std::move(label), std::move(f)}); return next_; }
  int button2(std::string_view label, F f) { all_.emplace_back(B{++next_, std::string(label), std::move(f)}); return next_; }
  void click(int id) { for (auto &b : all_) if (b.id == id && b.f) b.f(); }
};
int reg_e() { Ui ui; std::string s = "ok"; int i = ui.button(s, [] {}); ui.button2(s, [] {}); s += "!"; ui.click(i); return i; }


// What a smart pointer adopts.
struct Num { const int &id; };
struct Txt { std::string_view s; int k = 0; };
struct W { std::string_view s; explicit W(std::string_view t) : s(t) {} };
std::unique_ptr<Num> a1() { int n = 3; return std::unique_ptr<Num>(new Num{n}); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
void new_a2(std::unique_ptr<Num> &o) { int n = 3; o.reset(new Num{n}); } // expected-error {{a borrow of 'n' is stored in 'o', which outlives it [weavec-safe:escape]}}
void new_a3(std::unique_ptr<Num> &o) { int n = 3; o = std::unique_ptr<Num>(new Num{n}); } // expected-error {{a borrow of 'n' is stored in 'o', which outlives it [weavec-safe:escape]}}
void new_b2(std::unique_ptr<Txt> &o) { std::string n = "x"; o.reset(new Txt{n}); } // expected-error {{a borrow of 'n' is stored in 'o', which outlives it [weavec-safe:escape]}}
void new_b3(std::shared_ptr<Txt> &o) { std::string n = "x"; o.reset(new Txt{n}); } // expected-error {{'new' makes a block no object owns [weavec-safe:raw-owner]}} // expected-error {{a borrow of 'n' is stored in 'o', which outlives it [weavec-safe:escape]}}
void new_b4(std::unique_ptr<W> &o) { std::string n = "x"; o.reset(new W(n)); } // expected-error {{a borrow of 'n' is stored in 'o', which outlives it [weavec-safe:escape]}}
void new_b5(std::vector<std::unique_ptr<W>> &o) { std::string n = "x"; o.emplace_back(new W(n)); } // expected-error {{'new' makes a block no object owns [weavec-safe:raw-owner]}} // expected-error {{a borrow of 'n' is stored in 'o', which outlives it [weavec-safe:escape]}}
struct Has { std::unique_ptr<W> w; void new_f() { std::string n = "x"; w.reset(new W(n)); } // expected-error {{a borrow of 'n' is stored in 'this->w', which outlives it [weavec-safe:escape]}}
 void new_g(std::string_view t) { w.reset(new W(t)); } };
int new_c1() { std::unique_ptr<Num> v; { int n = 3; v.reset(new Num{n}); } return v->id; } // expected-error {{'v' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
std::size_t new_c2() { std::unique_ptr<W> v; { std::string n = "a"; v.reset(new W(n)); } return v->s.size(); } // expected-error {{'v' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
std::size_t new_c3() { std::unique_ptr<W> v; std::string n = "a"; v.reset(new W(n)); n += "b"; return v->s.size(); } // expected-error {{'v' points into 'n', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
std::size_t new_c4() { std::string n = "a"; std::unique_ptr<W> v(new W(n)); n += "b"; return v->s.size(); } // expected-error {{'v' points into 'n', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
std::size_t new_c5() { std::string n = "a"; std::unique_ptr<W> v; v.reset(new W("lit")); n += "b"; return v->s.size(); }
void new_d1(std::unique_ptr<std::string> &o) { std::string n = "x"; o.reset(new std::string(n)); }
void new_d2(std::unique_ptr<Txt> &o) { o.reset(new Txt{"abc"}); }
struct T { std::vector<int> v; std::string n; };
void new_d3(std::unique_ptr<T> &o) { std::vector<int> v{1}; std::string n; o.reset(new T{v, n}); }

struct Slots { std::vector<std::pair<int, F>> all; int last = 0; };
void number(std::shared_ptr<weavec::cell<Slots>> &p, F f) {
  auto s = p->write();
  s->all.emplace_back(++s->last, std::move(f));
}

// Copies of what they are given.
struct Item { int id; std::string s; F f; Item(const int &i, const std::string &t, F g) : id(i), s(t), f(std::move(g)) {} };
struct Plain { int a; double b; std::string_view name; };
struct View { std::string_view s; int k; View(std::string_view t, int n) : s(t), k(n) {} };
enum class E { A, B };
void ok_a1(std::vector<std::any> &v) { std::string n = "x"; int k = 1; v.emplace_back(n); v.push_back(n); v.emplace_back(k); v.insert(v.begin(), k); }
void ok_a2(std::map<std::string, std::any> &m) { std::string n = "x"; int k = 1; m.emplace(n, k); m[n] = n; m.try_emplace(n, n); m.insert_or_assign(n, k); }
void ok_a3(std::vector<Item> &v) { int k = 1; std::string n; v.emplace_back(k, n, [n] { (void)n; }); }
void ok_a4(std::vector<Plain> &v) { int k = 1; double d = 2; v.emplace_back(k, d, "x"); v.push_back({k, d, "y"}); }
void ok_a5(std::vector<View> &v) { int k = 1; v.emplace_back("abc", k); }
void ok_a6(std::map<int, View> &m) { int k = 1; m.emplace(k, View("a", k)); m.try_emplace(k, "a", k); m.erase(k); (void)m.find(k); m.insert_or_assign(k, View("z", k)); }
void ok_a7(std::map<E, F> &m) { E e = E::A; m.emplace(e, [] {}); m[e] = [] {}; m.erase(e); }
void ok_a8(std::vector<std::tuple<int, std::string_view, F>> &v) { int k = 1; v.emplace_back(k, "x", F{}); }
void ok_a9(std::vector<std::variant<int, std::string_view, F>> &v) { int k = 1; v.emplace_back(k); }
void ok_b1(std::optional<View> &o) { int k = 1; o.emplace("a", k); }
void ok_b2(std::vector<std::string_view> &v) { int k = 1; const char *t = "abc"; v.emplace_back(t, k); }
void ok_b3(std::deque<std::pair<int, F>> &v) { int k = 1; v.emplace_front(k, [k] { (void)k; }); }
void ok_b4(std::vector<std::shared_ptr<Item>> &v) { int k = 1; std::string s; v.emplace_back(std::make_shared<Item>(k, s, F{})); }
void ok_b5(std::unordered_map<std::string, std::pair<std::string, F>> &m) { std::string n = "x"; m.emplace(n, std::pair{n, F{}}); m.try_emplace(n, n, F{}); }
void ok_b6(std::map<std::string, F> &m) { std::string n = "x"; m.emplace(n, [n] { (void)n; }); }
void ok_b7(std::vector<std::vector<std::string_view>> &v) { std::size_t k = 3; v.emplace_back(k); v.emplace_back(k, "x"); }
void ok_b8(std::vector<std::vector<int>> &v) { std::vector<int> r{1}; v.emplace_back(r.begin(), r.end()); int n = 2; v.emplace_back(n, n); }
void ok_b9(std::vector<F> &v) { F f = [] {}; v.emplace_back(f); v.push_back(f); }
struct Task { std::string name; int pri; F run; };
void ok_c1(std::vector<Task> &v) { std::string n = "x"; int p = 1; v.emplace_back(n, p, F{}); v.push_back({n, p, F{}}); }
void ok_c2(std::list<std::pair<const Task *, int>> &v, const Task &WEAVEC_ESCAPES t) { int p = 1; v.emplace_back(&t, p); }
void ok_c3(std::set<std::pair<int, std::string_view>> &s) { int p = 1; s.emplace(p, "a"); }
void ok_c4(std::vector<std::any> &v) { Task t{"a", 1, {}}; v.emplace_back(t); const Task &r = t; v.push_back(r); }
void ok_c5(std::vector<std::pair<std::string, std::any>> &v) { std::string n = "k", x = "v"; v.emplace_back(n, x); }
