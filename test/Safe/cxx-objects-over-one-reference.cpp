// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendments 225 and 228: objects made over one reference, which
// may change through any of them what the others only refer to.
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <weavec.h>
namespace w155 {
struct Cat { std::map<std::string, int, std::less<>> items; std::vector<int> all; void add(int n) { all.push_back(n); } int size() const { return (int)all.size(); } };
class Order { Cat &cat_; std::vector<std::string> lines_; std::vector<std::function<void(int)>> on_;
public: explicit Order(Cat &c) : cat_(c) {} void add(int n) { cat_.add(n); lines_.push_back("x"); } Order &listen(std::function<void(int)> f) { on_.push_back(std::move(f)); return *this; } };
struct View { Cat &cat; std::vector<int>::iterator at; View(Cat &c) : cat(c), at(c.all.begin()) {} };
struct Adder { Cat &cat; explicit Adder(Cat &c) : cat(c) { c.add(1); } };
int a1(Cat &c) { Order a(c); Order b(c); a.add(1); b.add(2); a.add(3); return c.size(); }
int a2(Cat &c) { Order a(c); a.add(1); Order b(c); a.add(3); return c.size(); }
int a3(Cat &c) { Order a(c); a.listen([](int) {}).listen([](int) {}); Order b(c); a.add(3); return c.size(); }
int a4() { Cat c; Order a(c); a.listen([](int) {}); Order b(c); a.add(3); b.add(1); return c.size(); }
int a5() { Cat c; std::vector<std::string> log; Order a(c); a.listen([&log](int) { log.push_back("a"); }); Order b(c); a.add(3); b.add(1); return c.size(); }
int a6(Cat &c) { View v(c); Order b(c); return *v.at; }
int a7(Cat &c) { View v(c); Adder b(c); return *v.at; } // expected-error {{'v' was taken from 'c' before the call to 'Adder', which may change what 'c' owns [weavec-safe:stale-borrow]}}
int a8(Cat &c) { View v(c); Order b(c); b.add(1); return *v.at; } // expected-error {{'v' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int a9(Cat &c) { int &x = c.all.front(); Order b(c); return x; }
int b1(Cat &c) { int &x = c.all.front(); Adder b(c); return x; } // expected-error {{'x' was taken from 'c' before the call to 'Adder', which may change what 'c' owns [weavec-safe:stale-borrow]}}
struct Nest { Adder in; explicit Nest(Cat &c) : in(c) {} };
struct Nest2 { Order in; explicit Nest2(Cat &c) : in(c) {} void add() { in.add(1); } };
struct Nest3 { std::unique_ptr<Order> in; explicit Nest3(Cat &c) : in(std::make_unique<Order>(c)) {} void add() { in->add(1); } };
struct Nest4 { std::unique_ptr<Adder> in; explicit Nest4(Cat &c) : in(std::make_unique<Adder>(c)) {} };
struct Base { Cat &cat; explicit Base(Cat &c) : cat(c) { grow(); } void grow() { cat.add(1); } };
struct Derived : Base { using Base::Base; };
struct Def { Cat &cat; int n = grow(); explicit Def(Cat &c) : cat(c) {} int grow() { cat.add(1); return 1; } };
int b2(Cat &c) { int &x = c.all.front(); Nest b(c); return x; } // expected-error {{'x' was taken from 'c' before the call to 'Nest', which may change what 'c' owns [weavec-safe:stale-borrow]}}
int b3(Cat &c) { int &x = c.all.front(); Nest2 b(c); return x; }
int b4(Cat &c) { int &x = c.all.front(); Nest3 b(c); return x; }
int b5(Cat &c) { int &x = c.all.front(); Nest4 b(c); return x; } // expected-error {{'x' was taken from 'c' before the call to 'Nest4', which may change what 'c' owns [weavec-safe:stale-borrow]}}
int b6(Cat &c) { int &x = c.all.front(); Derived b(c); return x; } // expected-error {{'x' was taken from 'c' before the call to 'Base', which may change what 'c' owns [weavec-safe:stale-borrow]}}
int b7(Cat &c) { int &x = c.all.front(); Def b(c); return x; } // expected-error {{'x' was taken from 'c' before the call to 'Def', which may change what 'c' owns [weavec-safe:stale-borrow]}}
int b8(Cat &c) { int &x = c.all.front(); Nest2 b(c); b.add(); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int b9(Cat &c) { int &x = c.all.front(); Nest3 b(c); b.add(); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int c1(Cat &c) { int &x = c.all.front(); auto b = std::make_unique<Order>(c); return x; }
int c2(Cat &c) { int &x = c.all.front(); auto b = std::make_unique<Order>(c); b->add(1); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int c3(Cat &c) { int &x = c.all.front(); auto b = std::make_unique<Adder>(c); return x; } // expected-error {{'x' was taken from 'c' before the call to 'make_unique', which may change what 'c' owns [weavec-safe:stale-borrow]}}
struct Ext { Cat &cat; explicit Ext(Cat &c); };
int c4(Cat &c) { int &x = c.all.front(); Ext b(c); return x; } // expected-error {{'x' was taken from 'c' before the call to 'Ext', which may change what 'c' owns [weavec-safe:stale-borrow]}}
struct Dtor { Cat &cat; explicit Dtor(Cat &c) : cat(c) {} ~Dtor() { cat.add(1); } };
int c5(Cat &c) { int &x = c.all.front(); { Dtor b(c); } return x; } // expected-error {{'x' points into 'c', which the destructor of 'Dtor' may change [weavec-safe:stale-borrow]}}
int c6(Cat &c) { int &x = c.all.front(); Dtor b(c); return x; }
int c7(Cat &c) { int &x = c.all.front(); Order(c).add(2); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int c8(Cat &c) { int &x = c.all.front(); std::vector<Order> v; v.emplace_back(c); return x; }
int c9(Cat &c) { int &x = c.all.front(); std::vector<Order> v; v.emplace_back(c); v[0].add(1); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
} // namespace w155
namespace w156 {
struct Cat { std::vector<int> all; void add(int n) { all.push_back(n); } };
class O1 { Cat &cat_; public: explicit O1(Cat &c) : cat_(c) {} void add(int n) { cat_.add(n); } };
class O2 { Cat &cat_; std::string s_; public: explicit O2(Cat &c) : cat_(c) {} void add(int n) { cat_.add(n); } };
class O3 { Cat &cat_; int n_ = 0; public: O3(Cat &c) : cat_(c) {} void add(int n) { cat_.add(n); } };
class O4 { Cat &cat_; int n_; public: O4(Cat &c, int n) : cat_(c), n_(n) {} void add(int n) { cat_.add(n + n_); } };
void a1(Cat &c) { O1 a(c); O1 b(c); a.add(1); b.add(1); }
void a2(Cat &c) { O2 a(c); O2 b(c); a.add(1); b.add(1); }
void a3(Cat &c) { O3 a(c); O3 b(c); a.add(1); b.add(1); }
void a4(Cat &c) { O4 a(c, 1); O4 b(c, 1); a.add(1); b.add(1); }
} // namespace w156
namespace w157 {
struct Cat { std::vector<int> all; std::vector<std::string> s; void add(int n) { all.push_back(n); } };
class Order { Cat &cat_; public: explicit Order(Cat &c) : cat_(c) {} void add(int n) { cat_.add(n); } };
class Order2 { Cat &cat_; std::vector<std::string> l_; public: explicit Order2(Cat &c) : cat_(c) {} void add(int n) { cat_.add(n); l_.push_back("x"); } };
class Order3 { Cat &cat_; std::vector<std::function<void(int)>> l_; public: explicit Order3(Cat &c) : cat_(c) {} void add(int n) { cat_.add(n); } };
int a1(Cat &c) { Order b(c); int &x = c.all.front(); b.add(1); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int a2(Cat &c) { Order2 b(c); int &x = c.all.front(); b.add(1); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int a3(Cat &c) { Order3 b(c); int &x = c.all.front(); b.add(1); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
char a4(Cat &c) { Order b(c); std::string &x = c.s.front(); b.add(1); return x[0]; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int a5(Cat &c) { Order b(c); auto x = c.all.begin(); b.add(1); return *x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
} // namespace w157
namespace w158 {
struct Cat { std::vector<int> all; void add(int n) { all.push_back(n); } };
class Order3 { Cat &cat_; std::vector<std::function<void(int)>> l_; public: explicit Order3(Cat &c) : cat_(c) {} void add(int n) { cat_.add(n); } };
int a3(Cat &c) { Order3 b(c); int &x = c.all.front(); b.add(1); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
struct O4 { Cat &cat_; std::function<void(int)> l_; void add(int n) { cat_.add(n); } };
int a4(Cat &c) { O4 b{c, nullptr}; int &x = c.all.front(); b.add(1); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
struct O5 { Cat &cat_; std::function<void(int)> l_; explicit O5(Cat &c) : cat_(c) {}  void add(int n) { cat_.add(n); } };
int a5(Cat &c) { O5 b{c}; int &x = c.all.front(); b.add(1); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int a6(Cat &c, O5 &b) { int &x = c.all.front(); b.add(1); return x; }
struct O7 { Cat &cat; std::vector<int>::iterator at; explicit O7(Cat &c) : cat(c), at(c.all.begin()) {} void add(int n) { cat.add(n); } }; // expected-error {{'at' keeps a borrow of 'cat', which 'add' may have changed [weavec-safe:stale-borrow]}}
int a7(Cat &c) { O7 b{c}; int &x = c.all.front(); b.add(1); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int a8(Cat &c) { O7 b{c}; c.add(1); return *b.at; } // expected-error {{'b' points into 'c.all', which 'add' may have changed [weavec-safe:stale-borrow]}}
int a9(Cat &c) { O5 b{c}; c.add(1); b.add(2); return 1; }
struct O8 { Cat &cat; int *first; std::function<void(int)> l_; explicit O8(Cat &c) : cat(c), first(nullptr) {} void add(int n) { cat.add(n); } int size() const { return (int)cat.all.size(); } };
int b1(Cat &c) { O8 b{c}; int &x = c.all.front(); b.add(1); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int b2(Cat &c) { O8 b{c}; int &x = c.all.front(); int n = b.size(); return x + n; }
struct O9 { const Cat &cat; std::function<void(int)> l_; explicit O9(const Cat &c) : cat(c) {} void add(int n) { l_(n); } };
int b3(Cat &c) { O9 b{c}; int &x = c.all.front(); b.add(1); return x; }
} // namespace w158
namespace w161 {
struct Cat { std::vector<int> all; void add(int n) { all.push_back(n); } };
using Fn = std::function<void(int)>;
struct P { Cat &cat; Fn on; explicit P(Cat &c) : cat(c) {} void add(int n) { cat.add(n); } };
struct Q { Cat &cat; Fn on; std::vector<int>::iterator at{}; explicit Q(Cat &c) : cat(c) {} void first() { at = cat.all.begin(); } };
struct R { Cat &cat; Fn on; explicit R(Cat &c) : cat(c), on([&c](int n) { c.all[0] = n; }) {} }; // expected-error {{the lambda is kept by 'on' and captures 'c' by reference [weavec-safe:escape]}}
struct T { Cat &cat; std::function<int()> on; explicit T(Cat &c) : cat(c), on([it = c.all.begin()] { return *it; }) {} }; // expected-error {{the lambda is kept by 'on' and captures 'it', which holds a borrow [weavec-safe:escape]}}
struct U { Cat &cat; std::function<int()> on; explicit U(Cat &c) : cat(c) {} void set() { on = [it = cat.all.begin()] { return *it; }; } }; // expected-error {{the lambda is kept by 'this->on' and captures 'it', which holds a borrow [weavec-safe:escape]}}
struct V { Cat &cat; std::function<int()> on; explicit V(Cat &c) : cat(c) {} void set(std::function<int()> f) { on = std::move(f); } };
struct Base { Cat &cat; Fn on; explicit Base(Cat &c) : cat(c) {} };
struct W : Base { using Base::Base; void add(int n) { cat.add(n); } };
int a1(Cat &c) { P a(c); P b(c); a.add(1); b.add(2); return 0; }
int a2(Cat &c) { Q b(c); b.first(); c.add(1); return *b.at; } // expected-error {{'b' points into 'c.all', which 'add' may have changed [weavec-safe:stale-borrow]}}
int a3(Cat &c) { Q b(c); b.first(); P a(c); a.add(1); return *b.at; } // expected-error {{'b' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int a4(Cat &c) { R b(c); c.add(1); b.on(1); return 0; }
int a5(Cat &c) { T b(c); c.add(1); return b.on(); }
int a6(Cat &c) { U b(c); b.set(); c.add(1); return b.on(); }
int a7(Cat &c) { V b(c); b.set([it = c.all.begin()] { return *it; }); c.add(1); return b.on(); } // expected-error {{'b' points into 'c.all', which 'add' may have changed [weavec-safe:stale-borrow]}}
int a8(Cat &c) { V b(c); b.set([] { return 1; }); c.add(1); return b.on(); }
int a9(Cat &c) { W a(c); W b(c); a.add(1); b.add(1); return 1; }
int b1(Cat &c) { W a(c); int &x = c.all[0]; a.add(1); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int b2() { P *p; { Cat c; P a(c); p = &a; } return 1; }
P b3() { Cat c; P a(c); return a; } // expected-error {{what is returned points into 'c', which does not outlive the function [weavec-safe:escape]}}
std::unique_ptr<P> b4() { Cat c; return std::make_unique<P>(c); } // expected-error {{what is returned points into 'c', which does not outlive the function [weavec-safe:escape]}}
int b5() { std::unique_ptr<P> p; { Cat c; p = std::make_unique<P>(c); } p->add(1); return 1; } // expected-error {{'p' points into 'c', whose lifetime has ended [weavec-safe:stale-borrow]}}
int b6(Cat &c) { auto a = std::make_unique<P>(c); auto b = std::make_unique<P>(c); a->add(1); b->add(1); return 1; }
int b7(Cat &c) { auto a = std::make_unique<P>(c); int &x = c.all[0]; a->add(1); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int b8(Cat &c) { std::vector<P> v; v.emplace_back(c); int &x = c.all[0]; v[0].add(1); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int b9(Cat &c) { std::vector<P> v; v.emplace_back(c); v.emplace_back(c); v[0].add(1); v[1].add(1); return 1; }
} // namespace w161
namespace w167 {
struct Cat { std::vector<int> all; void add(int n) { all.push_back(n); } };
struct D { struct C { virtual ~C() = default; virtual int at(int) const = 0; }; std::unique_ptr<C> c; };
struct Open { std::vector<int> v; };
struct Open2 { std::vector<int> v; std::optional<D> d; };
using Fn = std::function<void(int)>;
class A1 { public: explicit A1(Cat &c) : cat(c) {} void add(int n) { cat.add(n); } Cat &cat; std::variant<Open, int> s = Open{}; };
class A2 { public: explicit A2(Cat &c) : cat(c) {} void add(int n) { cat.add(n); } Cat &cat; std::variant<Open2, int> s = 1; };
class A3 { public: explicit A3(Cat &c) : cat(c) {} void add(int n) { cat.add(n); } Cat &cat; std::optional<D> s; };
class A4 { public: explicit A4(Cat &c) : cat(c) {} void add(int n) { cat.add(n); } Cat &cat; std::unique_ptr<D::C> s; };
class A5 { public: explicit A5(Cat &c) : cat(c) {} void add(int n) { cat.add(n); } Cat &cat; std::variant<Open2, int> s = Open2{}; };
class A6 { public: explicit A6(Cat &c) : cat(c) {} void add(int n) { cat.add(n); } Cat &cat; std::unique_ptr<D::C> s; Fn f; };
class A7 { public: explicit A7(Cat &c) : cat(c) {} void add(int n) { cat.add(n); } Cat &cat; std::variant<Open, int> s = Open{}; Fn f; };
class A8 { public: explicit A8(Cat &c) : cat(c) {} void add(int n) { cat.add(n); } Cat &cat; std::variant<Open, int> s = Open{}; std::vector<std::function<void(const std::variant<Open, int> &)>> f; };
int a1(Cat &c) { A1 a(c); a.add(1); a.add(2); return 1; }
int a2(Cat &c) { A2 a(c); a.add(1); a.add(2); return 1; }
int a3(Cat &c) { A3 a(c); a.add(1); a.add(2); return 1; }
int a4(Cat &c) { A4 a(c); a.add(1); a.add(2); return 1; }
int a5(Cat &c) { A5 a(c); a.add(1); a.add(2); return 1; }
int a6(Cat &c) { A6 a(c); a.add(1); a.add(2); return 1; }
int a7(Cat &c) { A7 a(c); a.add(1); a.add(2); return 1; }
int a8(Cat &c) { A8 a(c); a.add(1); a.add(2); return 1; }
} // namespace w167
namespace w168 {
class Cat { struct Impl; std::unique_ptr<Impl> impl_; public: Cat(); ~Cat() WEAVEC_UNSAFE; void add(int n); int &at(int) WEAVEC_LIFETIMEBOUND; };
class A { Cat &cat; std::vector<int> v; public: explicit A(Cat &c) : cat(c) {} void add(int n) { cat.add(n); v.push_back(n); } int &front() { return v[0]; } };
int a1(Cat &c) { A a(c); a.add(1); a.add(2); A b(c); a.add(1); b.add(1); return 1; }
int a2(Cat &c) { A a(c); a.add(1); int &x = c.at(0); a.add(2); return x; } // expected-error {{'x' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int a3(Cat &c) { A a(c); a.add(1); int &x = a.front(); c.add(2); return x; }
struct Tree { std::vector<std::unique_ptr<Tree>> kids; int n = 0; void add() { kids.push_back(std::make_unique<Tree>()); } void drop() { kids.clear(); } };
class W { Tree &t; public: explicit W(Tree &t) : t(t) {} void drop() { t.drop(); } int n() { return t.n; } };
int b1(Tree &t) { W w(t); W k(*t.kids[0]); w.drop(); return k.n(); } // expected-error {{'k' points into 't', which the call to 'drop' may reach through its object [weavec-safe:stale-borrow]}}
int b2(Tree &t) { W w(t); w.drop(); w.drop(); return w.n(); }
class Cur { Tree *WEAVEC_BORROWED t; public: explicit Cur(Tree &t WEAVEC_LIFETIMEBOUND) : t(&t) {} void down() { t = t->kids[0].get(); } void drop() { t->drop(); } int n() { return t->n; } };
int b3(Tree &t) { Cur w(t); w.down(); t.drop(); return w.n(); } // expected-error {{'w' points into 't.kids', which 'drop' may have changed [weavec-safe:stale-borrow]}}
int b4(Tree &t) { Cur w(t); w.drop(); return w.n(); }
} // namespace w168
namespace w169 {
struct Cat { std::vector<int> all; std::string text; void add(int n) { all.push_back(n); } };
class V1 { Cat &cat; std::vector<int>::iterator at; public: explicit V1(Cat &c) : cat(c), at(c.all.begin()) {} void add(int n) { cat.add(n); } int get() { return *at; } }; // expected-error {{'at' keeps a borrow of 'cat', which 'add' may have changed [weavec-safe:stale-borrow]}}
class V2 { Cat &cat; std::vector<int>::iterator at; public: explicit V2(Cat &c) : cat(c), at(c.all.begin()) {} void add(int n) { cat.add(n); at = cat.all.begin(); } int get() { return *at; } };
class V3 { Cat &cat; std::string_view s; public: V3(Cat &c, std::string_view s) : cat(c), s(s) {} void add(int n) { cat.text += "x"; } std::size_t get() { return s.size(); } };
int a2(Cat &c) { V2 v(c); v.add(1); v.add(2); return v.get(); }
int a3(Cat &c) { V3 v(c, c.text); v.add(1); return (int)v.get(); } // expected-error {{'c.text' points into 'c', which 'V3' may change [weavec-safe:call-alias]}} // expected-error {{'s' of 'v' may point into 'c', which 'add' may change through its member 'cat' [weavec-safe:call-alias]}} // expected-error {{'s' of 'v' may point into 'c', which 'get' may change through its member 'cat' [weavec-safe:call-alias]}}
int a4(Cat &c) { std::string t = "x"; V3 v(c, t); v.add(1); return (int)v.get(); }
int a5(Cat &c) { V2 v(c); V2 w(c); v.add(1); return w.get(); } // expected-error {{'w' points into 'c', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
struct V4 { Cat &cat; std::string_view s; void add(int n) { cat.text += "x"; } };
int a6(Cat &c) { V4 v{c, c.text}; v.add(1); return (int)v.s.size(); } // expected-error {{'s' of 'v' may point into 'c', which 'add' may change through its member 'cat' [weavec-safe:call-alias]}}
int a7(Cat &c) { V4 v{c, "x"}; v.add(1); return (int)v.s.size(); }
int a8(Cat &c) { V4 v{c, "x"}; v.s = c.text; v.add(1); return (int)v.s.size(); } // expected-error {{'s' of 'v' may point into 'c', which 'add' may change through its member 'cat' [weavec-safe:call-alias]}}
} // namespace w169
