// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 240: a callable that is given by value goes into what a
// function returns, or where its body says; callers answer for what it holds.
#include <any>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>

namespace n1 {
struct Node { virtual ~Node() = default; virtual void run() = 0; };
struct Leaf : Node { explicit Leaf(std::function<void()> f) : f_(std::move(f)) {} void run() override { f_(); } std::function<void()> f_; };
struct Seq : Node { Seq &add(std::unique_ptr<Node> n) { all_.push_back(std::move(n)); return *this; } void run() override { for (auto &n : all_) n->run(); } std::vector<std::unique_ptr<Node>> all_; };
struct Rep : Node { explicit Rep(std::unique_ptr<Node> n) : n_(std::move(n)) {} void run() override { n_->run(); } std::unique_ptr<Node> n_; };
std::unique_ptr<Node> leaf(std::function<void()> f) { return std::make_unique<Leaf>(std::move(f)); }
std::unique_ptr<Node> leaf2(std::function<void()> f);
std::function<void()> a0(int &n) { return [&n] { ++n; }; } // expected-error {{the callable that is returned captures 'n' by reference, and its type does not show it [weavec-safe:escape]}}
std::function<void()> a1(int &n WEAVEC_LIFETIMEBOUND) { return [&n] { ++n; }; }
std::unique_ptr<Node> a2(int &n WEAVEC_LIFETIMEBOUND) { return leaf([&n] { ++n; }); }
std::unique_ptr<Node> a3(int &n WEAVEC_LIFETIMEBOUND) { return leaf2([&n] { ++n; }); }
std::unique_ptr<Node> a4(int &n WEAVEC_LIFETIMEBOUND) { return std::make_unique<Leaf>([&n] { ++n; }); }
std::unique_ptr<Node> a5(int &n WEAVEC_LIFETIMEBOUND) { auto s = std::make_unique<Seq>(); s->add(leaf([&n] { ++n; })); return s; }
std::unique_ptr<Node> a6(int &n WEAVEC_LIFETIMEBOUND) { return std::make_unique<Rep>(leaf([&n] { ++n; })); }
std::unique_ptr<Node> a7(int &n WEAVEC_LIFETIMEBOUND) { auto s = std::make_unique<Seq>(); s->add(std::make_unique<Leaf>([&n] { ++n; })); return s; }
std::unique_ptr<Node> a8(int &n WEAVEC_LIFETIMEBOUND) { Leaf l([&n] { ++n; }); return std::make_unique<Leaf>(l); }
void b1(int &n) { auto p = leaf([&n] { ++n; }); p->run(); }
void b2(int &n) { auto p = leaf2([&n] { ++n; }); p->run(); }
void b3(int &n) { Seq s; s.add(leaf([&n] { ++n; })); s.run(); }
void b4(int &n) { Seq s; s.add(std::make_unique<Leaf>([&n] { ++n; })); s.run(); }
void c1(int &n, Seq &s) { s.add(leaf([&n] { ++n; })); } // expected-error {{'s' would keep a borrow of the parameter 'n', which is lent for the call only [weavec-safe:escape]}}
void c2(int &n, Seq &s) { s.add(std::make_unique<Leaf>([&n] { ++n; })); } // expected-error {{'s' would keep a borrow of the parameter 'n', which is lent for the call only [weavec-safe:escape]}}
std::unique_ptr<Node> c3(int &n) { return leaf([&n] { ++n; }); } // expected-error {{what is returned holds a borrow of 'n', which its type 'std::unique_ptr<Node>' does not show [weavec-safe:escape]}}
std::unique_ptr<Node> d1() { int n = 0; return leaf([&n] { ++n; }); } // expected-error {{'leaf([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
std::unique_ptr<Node> d2() { int n = 0; return a2(n); } // expected-error {{'a2(n)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
void d3() { int n = 0; auto p = a2(n); p->run(); }
void d4() { std::unique_ptr<Node> p; { int n = 0; p = a2(n); } p->run(); } // expected-error {{'p' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
} // namespace n1
namespace n2 {
struct Node { virtual ~Node() = default; virtual void run() = 0; };
struct Leaf : Node { explicit Leaf(std::function<void()> f) : f_(std::move(f)) {} void run() override { f_(); } std::function<void()> f_; };
struct Box { std::function<void()> f; int k = 0; };
class Rule { public: explicit Rule(std::function<void()> f) : f_(std::move(f)) {} void run() const { f_(); } private: std::function<void()> f_; };
std::unique_ptr<Node> leaf(std::function<void()> f) { return std::make_unique<Leaf>(std::move(f)); }
std::unique_ptr<Node> leaf2(std::function<void()> f);
Box box(std::function<void()> f) { return Box{std::move(f), 1}; }
Box box2(std::function<void()> f);
Rule rule2(std::function<void()> f);
int count2(std::function<void()> f);
std::function<void()> twice(std::function<void()> f) { return [f = std::move(f)] { f(); f(); }; }
std::function<void()> twice2(std::function<void()> f);
void a1() { int n = 0; auto p = leaf([&n] { ++n; }); p->run(); }
void a2() { int n = 0; auto p = leaf2([&n] { ++n; }); p->run(); }
void a3() { int n = 0; auto p = box([&n] { ++n; }); p.f(); }
void a4() { int n = 0; auto p = box2([&n] { ++n; }); p.f(); }
void a5() { int n = 0; auto p = rule2([&n] { ++n; }); p.run(); }
void a6() { int n = 0; auto p = twice([&n] { ++n; }); p(); }
void a7() { int n = 0; auto p = twice2([&n] { ++n; }); p(); }
void a8() { int n = 0; count2([&n] { ++n; }); } // expected-error {{the lambda is kept by what 'count2' keeps and captures 'n' by reference [weavec-safe:escape]}}
void b1() { std::unique_ptr<Node> p; { int n = 0; p = leaf([&n] { ++n; }); } p->run(); } // expected-error {{'p' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void b2() { std::unique_ptr<Node> p; { int n = 0; p = leaf2([&n] { ++n; }); } p->run(); } // expected-error {{'p' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
Box b3() { int n = 0; return box([&n] { ++n; }); } // expected-error {{'box([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
void b4() { std::vector<Rule> v; { int n = 0; v.push_back(rule2([&n] { ++n; })); } v[0].run(); } // expected-error {{'v' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
} // namespace n2
namespace n3 {
using F = std::function<void()>;
struct Node { virtual ~Node() = default; virtual void run() = 0; };
struct Leaf : Node { explicit Leaf(F f) : f_(std::move(f)) {} void run() override { f_(); } F f_; };
struct Box { F f; int k = 0; };
class Rule { public: explicit Rule(F f) : f_(std::move(f)) {} void run() const { f_(); } private: F f_; };
Box box(F f) { return Box{std::move(f), 1}; }
Rule rule(F f) { return Rule(std::move(f)); }
F twice(F f) { return [f = std::move(f)] { f(); f(); }; }
std::unique_ptr<Node> leaf(F f) { return std::make_unique<Leaf>(std::move(f)); }
void a1(std::vector<Rule> &v) { int n = 0; v.push_back(rule([&n] { ++n; })); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void a2(std::vector<Rule> &v) { int n = 0; v.push_back(Rule([&n] { ++n; })); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void a3(std::vector<Box> &v) { int n = 0; v.push_back(box([&n] { ++n; })); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void a4(std::vector<F> &v) { int n = 0; v.push_back(twice([&n] { ++n; })); } // expected-error {{'twice([&n] { ++n; })' is kept by 'v' and holds a borrow of 'n' [weavec-safe:escape]}}
void a5(std::vector<std::unique_ptr<Node>> &v) { int n = 0; v.push_back(leaf([&n] { ++n; })); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void a6(std::map<int, Box> &v) { int n = 0; v[1] = box([&n] { ++n; }); } // expected-error {{a borrow of 'n' is stored in 'v[1]', which outlives it [weavec-safe:escape]}}
void a7(std::map<int, Rule> &v) { int n = 0; v.emplace(1, rule([&n] { ++n; })); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void a8(std::optional<Rule> &v) { int n = 0; v = rule([&n] { ++n; }); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void a9(Box &v) { int n = 0; v = box([&n] { ++n; }); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void b1(Box &v) { int n = 0; v.f = twice([&n] { ++n; }); } // expected-error {{'twice([&n] { ++n; })' is kept by 'v.f' and holds a borrow of 'n' [weavec-safe:escape]}}
void b2(Box &v) { int n = 0; v.f = twice(twice([&n] { ++n; })); } // expected-error {{'twice(twice([&n] { ++n; }))' is kept by 'v.f' and holds a borrow of 'n' [weavec-safe:escape]}}
void b3(Box &v) { int n = 0; auto t = twice([&n] { ++n; }); v.f = t; } // expected-error {{'t' is kept by 'v.f' and holds a borrow of 'n' [weavec-safe:escape]}}
void b4(Box &v) { int n = 0; auto t = box([&n] { ++n; }); v = t; } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void b5(Box &v) { int n = 0; auto t = box([&n] { ++n; }); v.f = std::move(t.f); } // expected-error {{'std::move(t.f)' is kept by 'v.f' and holds a borrow of 'n' [weavec-safe:escape]}}
void b6(std::vector<std::unique_ptr<Node>> &v) { int n = 0; auto t = leaf([&n] { ++n; }); v.push_back(std::move(t)); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
F b7() { int n = 0; return twice([&n] { ++n; }); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
F b8() { int n = 0; auto t = twice([&n] { ++n; }); return t; } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
Rule b9() { int n = 0; auto t = rule([&n] { ++n; }); return t; } // expected-error {{'t' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
Rule c1() { int n = 0; return rule(twice([&n] { ++n; })); } // expected-error {{'rule(twice([&n] { ++n; }))' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
void c2() { F f; { int n = 0; f = twice([&n] { ++n; }); } f(); } // expected-error {{'f' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void c3() { std::optional<Rule> f; { int n = 0; f = rule([&n] { ++n; }); } f->run(); } // expected-error {{'f' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void c4() { std::vector<Box> f; { int n = 0; f.push_back(box([&n] { ++n; })); } f[0].f(); } // expected-error {{'f' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void c5() { std::vector<Box> f; int n = 0; f.push_back(box([&n] { ++n; })); f[0].f(); }
void c6() { int n = 0; std::vector<Rule> f; f.push_back(rule([&n] { ++n; })); f[0].run(); }
void c7() { std::vector<int> v{1}; int &x = v[0]; auto t = twice([&v] { v.push_back(1); }); t(); ++x; } // expected-error {{'x' was taken from 'v' before the call of 't', which may change what 't' holds, 'v' [weavec-safe:stale-borrow]}}
void c8() { std::vector<int> v{1}; int &x = v[0]; auto t = rule([&v] { v.push_back(1); }); t.run(); ++x; } // expected-error {{'x' was taken from 'v' before the call to 'run', which may call 't', which may change what 't' holds, 'v' [weavec-safe:stale-borrow]}}
void c9() { std::vector<int> v{1}; int &x = v[0]; auto t = leaf([&v] { v.push_back(1); }); t->run(); ++x; } // expected-error {{'x' points into 'v', which the virtual call to 'run' may reach through 't' [weavec-safe:stale-borrow]}}
void d1() { std::vector<int> v{1}; int &x = v[0]; auto t = twice([&x] { ++x; }); v.clear(); t(); } // expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
} // namespace n3
namespace n4 {
using F = std::function<void()>;
struct Node { virtual ~Node() = default; virtual void run() = 0; };
struct Leaf : Node { explicit Leaf(F f) : f_(std::move(f)) {} void run() override { f_(); } F f_; };
struct Box { F f; int k = 0; };
class Rule { public: explicit Rule(F f) : f_(std::move(f)) {} void run() const { f_(); } private: F f_; };
struct Reg { std::vector<F> all; std::map<std::string, Rule> rules; F last; };
Box k1(F f, Reg &r) { r.all.push_back(f); return Box{std::move(f), 1}; }
Box k2(F f, Reg &r) { r.last = f; return Box{std::move(f), 1}; }
Box k3(F f, Reg &r) { r.rules.emplace("x", Rule(f)); return Box{}; }
Box k4(F f, Reg &r) { F g = f; r.all.push_back(std::move(g)); return Box{}; }
Box k5(F f, Reg &r) { r.last = [f] { f(); }; return Box{}; }
Box k6(F f, Reg &r) { Box b{f, 1}; r.last = b.f; return b; }
Box k7(F f, std::vector<Box> &r) { Box b{std::move(f), 1}; r.push_back(b); return b; }
Box k8(F f, std::vector<std::unique_ptr<Node>> &r) { r.push_back(std::make_unique<Leaf>(f)); return Box{}; }
Box k9(F f, F &r) { std::swap(f, r); return Box{}; }
Box m1(F f, F &r) { r.swap(f); return Box{}; }
Box m2(F f, F *r) { *r = std::move(f); return Box{}; }
struct Maker { Reg reg; Box make(F f) { reg.last = f; return Box{std::move(f)}; } Box ok(F f) { return Box{std::move(f)}; } Box ok2(F f) const; Box ok3(F f); static Box st(F f); };
Box m3(F f, Maker &m) { return m.make(std::move(f)); }
Box m4(F f, Reg &r) { return k1(std::move(f), r); }
void u1(Reg &r) { int n = 0; k1([&n] { ++n; }, r); } // expected-error {{the lambda is kept by what 'k1' keeps and captures 'n' by reference [weavec-safe:escape]}}
void u2(Reg &r) { int n = 0; k2([&n] { ++n; }, r); } // expected-error {{the lambda is kept by what 'k2' keeps and captures 'n' by reference [weavec-safe:escape]}}
void u3(Reg &r) { int n = 0; k3([&n] { ++n; }, r); } // expected-error {{the lambda is kept by what 'k3' keeps and captures 'n' by reference [weavec-safe:escape]}}
void u4(Reg &r) { int n = 0; k4([&n] { ++n; }, r); } // expected-error {{the lambda is kept by what 'k4' keeps and captures 'n' by reference [weavec-safe:escape]}}
void u5(Reg &r) { int n = 0; k5([&n] { ++n; }, r); } // expected-error {{the lambda is kept by what 'k5' keeps and captures 'n' by reference [weavec-safe:escape]}}
void u6(Reg &r) { int n = 0; k6([&n] { ++n; }, r); } // expected-error {{the lambda is kept by what 'k6' keeps and captures 'n' by reference [weavec-safe:escape]}}
void u7(std::vector<Box> &r) { int n = 0; k7([&n] { ++n; }, r); } // expected-error {{the lambda is kept by what 'k7' keeps and captures 'n' by reference [weavec-safe:escape]}}
void u8(std::vector<std::unique_ptr<Node>> &r) { int n = 0; k8([&n] { ++n; }, r); } // expected-error {{the lambda is kept by what 'k8' keeps and captures 'n' by reference [weavec-safe:escape]}}
void u9(F &r) { int n = 0; k9([&n] { ++n; }, r); } // expected-error {{the lambda is kept by what 'k9' keeps and captures 'n' by reference [weavec-safe:escape]}}
void v1(F &r) { int n = 0; m1([&n] { ++n; }, r); } // expected-error {{the lambda is kept by what 'm1' keeps and captures 'n' by reference [weavec-safe:escape]}}
void v2(F &r) { int n = 0; m2([&n] { ++n; }, &r); } // expected-error {{the lambda is kept by what 'm2' keeps and captures 'n' by reference [weavec-safe:escape]}}
void v3(Maker &m) { int n = 0; m.make([&n] { ++n; }); } // expected-error {{the lambda is kept by what 'make' keeps and captures 'n' by reference [weavec-safe:escape]}}
void v4(Maker &m) { int n = 0; m3([&n] { ++n; }, m); } // expected-error {{the lambda is kept by what 'm3' keeps and captures 'n' by reference [weavec-safe:escape]}}
void v5(Reg &r) { int n = 0; m4([&n] { ++n; }, r); } // expected-error {{the lambda is kept by what 'm4' keeps and captures 'n' by reference [weavec-safe:escape]}}
void v6(Maker &m) { int n = 0; m.ok([&n] { ++n; }).f(); }
void v7(Maker &m) { int n = 0; m.ok2([&n] { ++n; }).f(); } // expected-error {{the lambda is kept by what 'ok2' keeps and captures 'n' by reference [weavec-safe:escape]}}
void v8(Maker &m) { int n = 0; m.ok3([&n] { ++n; }).f(); } // expected-error {{the lambda is kept by what 'ok3' keeps and captures 'n' by reference [weavec-safe:escape]}}
void v9() { int n = 0; Maker::st([&n] { ++n; }).f(); }
template <class T> Box t1(F f, T &r) { r.push_back(f); return Box{f}; }
template <class T> Box t2(F f, T &r) { return Box{f, static_cast<int>(r.size())}; }
void w1(std::vector<F> &r) { int n = 0; t1([&n] { ++n; }, r); } // expected-error {{the lambda is kept by what 't1' keeps and captures 'n' by reference [weavec-safe:escape]}}
void w2(std::vector<F> &r) { int n = 0; t2([&n] { ++n; }, r).f(); }
void w3(Reg &r) { int n = 0; auto mk = [&r](F f) { r.last = f; return Box{f}; }; mk([&n] { ++n; }); } // expected-error {{the lambda is kept by what the lambda keeps and captures 'n' by reference [weavec-safe:escape]}}
void w4() { int n = 0; auto mk = [](F f) { return Box{std::move(f)}; }; mk([&n] { ++n; }).f(); }
} // namespace n4
namespace n5 {
using F = std::function<void()>;
struct Box { F f; int k = 0; };
class Rule { public: explicit Rule(F f) : f_(std::move(f)) {} void run() const { f_(); } private: F f_; };
Box t3(F f, std::vector<F> &r) { return Box{f, static_cast<int>(r.size())}; }
Box t4(F f, std::vector<F> &r) { r.clear(); return Box{std::move(f), 1}; }
Rule t5(F f, std::vector<F> &r) { r.clear(); return Rule(std::move(f)); }
Rule t6(const F &f, std::vector<F> &r) { r.clear(); return Rule(f); }
F t7(F f, std::vector<F> &r) { r.clear(); return [f] { f(); }; }
void t8(F f, std::vector<F> &r) { r.clear(); f(); }
void w3(std::vector<F> &r) { int n = 0; t3([&n] { ++n; }, r).f(); }
void w4(std::vector<F> &r) { int n = 0; t4([&n] { ++n; }, r).f(); }
void w5(std::vector<F> &r) { int n = 0; t5([&n] { ++n; }, r).run(); }
void w6(std::vector<F> &r) { int n = 0; t6([&n] { ++n; }, r).run(); }
void w7(std::vector<F> &r) { int n = 0; t7([&n] { ++n; }, r)(); }
void w8(std::vector<F> &r) { int n = 0; t8([&n] { ++n; }, r); } // expected-error {{the lambda is kept by what 't8' keeps and captures 'n' by reference [weavec-safe:escape]}}
} // namespace n5
namespace n6 {
using F = std::function<void()>;
struct Node { virtual ~Node() = default; virtual void run() = 0; };
struct Leaf : Node { explicit Leaf(F f) : f_(std::move(f)) {} void run() override { f_(); } F f_; };
struct Box { F f; int k = 0; };
class Rule { public: explicit Rule(F f) : f_(std::move(f)) {} void run() const { f_(); } private: F f_; };
F r1(int &n WEAVEC_LIFETIMEBOUND) { return [&n] { ++n; }; }
Rule r2(int &n WEAVEC_LIFETIMEBOUND) { return Rule([&n] { ++n; }); }
Box r3(int &n WEAVEC_LIFETIMEBOUND) { return Box{[&n] { ++n; }, 1}; }
std::unique_ptr<Node> r4(int &n WEAVEC_LIFETIMEBOUND) { return std::make_unique<Leaf>([&n] { ++n; }); }
std::vector<F> r5(int &n WEAVEC_LIFETIMEBOUND) { return {[&n] { ++n; }}; }
F s1(int &n WEAVEC_LIFETIMEBOUND);
Rule s2(int &n WEAVEC_LIFETIMEBOUND);
Box s3(int &n WEAVEC_LIFETIMEBOUND);
std::unique_ptr<Node> s4(int &n WEAVEC_LIFETIMEBOUND);
void a1() { F e; { int n = 0; e = r1(n); } e(); } // expected-error {{'e' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a2() { std::unique_ptr<Rule> e; { int n = 0; e = std::make_unique<Rule>(r2(n)); } e->run(); } // expected-error {{'e' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a3() { Box e; { int n = 0; e = r3(n); } e.f(); } // expected-error {{'e' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a4() { std::unique_ptr<Node> e; { int n = 0; e = r4(n); } e->run(); } // expected-error {{'e' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a5() { std::vector<F> e; { int n = 0; e = r5(n); } e[0](); } // expected-error {{'e' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void b1() { F e; { int n = 0; e = s1(n); } e(); } // expected-error {{'e' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void b2() { std::vector<Rule> e; { int n = 0; e.push_back(s2(n)); } e[0].run(); } // expected-error {{'e' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void b3() { Box e; { int n = 0; e = s3(n); } e.f(); } // expected-error {{'e' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void b4() { std::unique_ptr<Node> e; { int n = 0; e = s4(n); } e->run(); } // expected-error {{'e' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
F c1() { int n = 0; return r1(n); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
Rule c2() { int n = 0; return r2(n); } // expected-error {{'r2(n)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
Box c3() { int n = 0; return r3(n); } // expected-error {{'r3(n)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
std::unique_ptr<Node> c4() { int n = 0; return r4(n); } // expected-error {{'r4(n)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
void d1(F &o) { int n = 0; o = r1(n); } // expected-error {{'r1(n)' is kept by 'o' and holds a borrow of 'n' [weavec-safe:escape]}}
void d2(std::vector<Rule> &o) { int n = 0; o.push_back(r2(n)); } // expected-error {{a borrow of 'n' is stored in 'o', which outlives it [weavec-safe:escape]}}
void d3(Box &o) { int n = 0; o = r3(n); } // expected-error {{a borrow of 'n' is stored in 'o', which outlives it [weavec-safe:escape]}}
void d4(std::vector<std::unique_ptr<Node>> &o) { int n = 0; o.push_back(r4(n)); } // expected-error {{a borrow of 'n' is stored in 'o', which outlives it [weavec-safe:escape]}}
void e1() { int n = 0; auto a = r1(n); auto b = r2(n); auto c = r3(n); auto d = r4(n); a(); b.run(); c.f(); d->run(); }
} // namespace n6
namespace n7 {
using F = std::function<void()>;
struct Node { virtual ~Node() = default; virtual void run() = 0; };
F r1(int &n WEAVEC_LIFETIMEBOUND);
std::unique_ptr<Node> r4(int &n WEAVEC_LIFETIMEBOUND);
struct Pt { int x, y; };
std::unique_ptr<Node> r5(Pt &n WEAVEC_LIFETIMEBOUND);
F r6(Pt &n WEAVEC_LIFETIMEBOUND);
void e1() { int n = 0; auto a = r1(n); auto d = r4(n); a(); d->run(); }
void e2() { Pt n{}; auto a = r6(n); auto d = r5(n); a(); d->run(); }
void e3() { int n = 0; auto d = r4(n); ++n; d->run(); n = 4; d->run(); }
void e4() { int n = 0; auto d = r4(n); auto e = r4(n); e->run(); d->run(); }
} // namespace n7
