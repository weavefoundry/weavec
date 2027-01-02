// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 221: a polymorphic object that borrows from this object
// goes into no parameter where callers do not see it. So a call takes nothing of
// the object it is called on to be in one.
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
namespace w131 {
struct Shape { virtual ~Shape() = default; virtual void draw() const = 0; };
struct D1 { std::vector<std::unique_ptr<Shape>> s; };
struct D2 { std::vector<std::function<void()>> s; };
struct D3 { std::vector<std::string> s; };
template <class D> struct Cmd { virtual ~Cmd() = default; virtual void apply(D &d) = 0; virtual void undo(D &d) = 0; };
template <class D> struct Hist {
  std::vector<std::unique_ptr<Cmd<D>>> done;
  void run(D &d, std::unique_ptr<Cmd<D>> c) { c->apply(d); done.push_back(std::move(c)); }
  void undo(D &d) { done.back()->undo(d); done.pop_back(); }
  int depth() const { return (int)done.size(); }
};
void a(std::unique_ptr<Cmd<D1>> c) { D1 d; Hist<D1> h; h.run(d, std::move(c)); h.undo(d); h.undo(d); (void)d.s.size(); }
void b(std::unique_ptr<Cmd<D2>> c) { D2 d; Hist<D2> h; h.run(d, std::move(c)); h.undo(d); h.undo(d); (void)d.s.size(); }
void e(std::unique_ptr<Cmd<D3>> c) { D3 d; Hist<D3> h; h.run(d, std::move(c)); h.undo(d); h.undo(d); (void)d.s.size(); }
void f(std::unique_ptr<Cmd<D1>> c) { D1 d; c->undo(d); c.reset(); d.s[0]->draw(); }
void g(std::unique_ptr<Cmd<D2>> c) { D2 d; c->undo(d); c.reset(); d.s[0](); }
} // namespace w131
namespace w134 {
struct Shape { virtual ~Shape() = default; virtual void draw() const = 0; };
struct View final : Shape { explicit View(std::string_view s WEAVEC_LIFETIMEBOUND) : s_(s) {} void draw() const override { (void)s_.size(); } std::string_view s_; };
struct D { std::vector<std::function<void()>> s; std::vector<std::unique_ptr<Shape>> t; };
struct Cmd { virtual ~Cmd() = default; virtual void apply(D &d) = 0; };
struct A1 final : Cmd { std::string n; void apply(D &d) override { d.s.push_back([this] { (void)n.size(); }); } }; // expected-error {{the lambda is kept by 'd.s' and captures 'this' [weavec-safe:escape]}}
struct A2 final : Cmd { std::string n; void apply(D &d) override { d.t.push_back(std::make_unique<View>(n)); } }; // expected-error {{'d.t' would keep a borrow of 'n', which its type does not show, and callers of 'apply' do not see it [weavec-safe:escape]}}
struct A3 final : Cmd { std::string n; void apply(D &d) override { std::string_view v = n; d.s.push_back([v] { (void)v.size(); }); } }; // expected-error {{the lambda is kept by 'd.s' and captures 'v', which holds a borrow [weavec-safe:escape]}}
struct A4 final : Cmd { std::string n; void apply(D &d) override { std::string_view v = n; auto p = std::make_unique<View>(v); d.t.push_back(std::move(p)); } }; // expected-error {{'d.t' would keep a borrow of 'n', which its type does not show, and callers of 'apply' do not see it [weavec-safe:escape]}}
struct A5 final : Cmd { std::vector<std::function<void()>> n; void apply(D &d) override { for (auto &f : n) d.s.push_back(f); } };
struct A6 final : Cmd { std::string n; void put(D &d) { d.t.push_back(std::make_unique<View>(n)); } void apply(D &d) override { put(d); } }; // expected-error {{'d' would keep a borrow of 'n', which its type does not show, and callers of 'apply' do not see it [weavec-safe:escape]}}
struct A7 final : Cmd { std::string n; void put(std::vector<std::unique_ptr<Shape>> &d) { d.push_back(std::make_unique<View>(n)); } void apply(D &d) override { put(d.t); } }; // expected-error {{'d.t' would keep a borrow of 'n', which its type does not show, and callers of 'apply' do not see it [weavec-safe:escape]}}
struct B { std::string n; void apply(D &d); };
void B::apply(D &d) { d.t.push_back(std::make_unique<View>(n)); } // expected-error {{'d.t' would keep a borrow of 'n', which its type does not show, and callers of 'apply' do not see it [weavec-safe:escape]}}
void use(std::unique_ptr<Cmd> c) { D d; c->apply(d); c.reset(); d.s[0](); d.t[0]->draw(); }
void use2() { D d; { B b; b.apply(d); } d.t[0]->draw(); } // expected-error {{'d' points into 'b', whose lifetime has ended [weavec-safe:stale-borrow]}}
} // namespace w134
namespace w136 {
struct Shape { virtual ~Shape() = default; virtual void draw() const = 0; };
struct View final : Shape { explicit View(std::string_view s WEAVEC_LIFETIMEBOUND) : s_(s) {} void draw() const override { (void)s_.size(); } std::string_view s_; };
struct D { std::vector<std::unique_ptr<Shape>> t; };
struct Cmd { virtual ~Cmd() = default; virtual void apply(D &d) = 0; };
static void put(D &d, std::string_view WEAVEC_ESCAPES n) { d.t.push_back(std::make_unique<View>(n)); }
struct A1 final : Cmd { std::string n; void apply(D &d) override { put(d, n); } }; // expected-error {{what 'put' keeps would keep a borrow of 'n', which the same object owns and callers do not see kept [weavec-safe:escape]}} // expected-error {{'d' would keep a borrow of 'n', which its type does not show, and callers of 'apply' do not see it [weavec-safe:escape]}}
struct A6 final : Cmd { std::string n; void put(D &d) { d.t.push_back(std::make_unique<View>(n)); } void apply(D &d) override { put(d); } }; // expected-error {{'d' would keep a borrow of 'n', which its type does not show, and callers of 'apply' do not see it [weavec-safe:escape]}}
struct A7 final : Cmd { std::string n; void put(std::vector<std::unique_ptr<Shape>> &d) { d.push_back(std::make_unique<View>(n)); } void apply(D &d) override { put(d.t); } }; // expected-error {{'d.t' would keep a borrow of 'n', which its type does not show, and callers of 'apply' do not see it [weavec-safe:escape]}}
struct A8 final : Cmd { std::string n; std::unique_ptr<Shape> make() { return std::make_unique<View>(n); } void apply(D &d) override { d.t.push_back(make()); } }; // expected-error {{what is returned holds a borrow of 'n', which its type 'std::unique_ptr<Shape>' does not show [weavec-safe:escape]}}
struct A9 final : Cmd { std::string n; void apply(D &d) override { std::vector<std::unique_ptr<Shape>> v; v.push_back(std::make_unique<View>(n)); d.t = std::move(v); } }; // expected-error {{'d.t' would keep a borrow of 'n', which its type does not show, and callers of 'apply' do not see it [weavec-safe:escape]}}
struct A10 final : Cmd { std::string n; void apply(D &d) override { D e; e.t.push_back(std::make_unique<View>(n)); std::swap(d, e); } }; // expected-error {{'d' would keep a borrow of 'n', which its type does not show, and callers of 'apply' do not see it [weavec-safe:escape]}}
struct A11 final : Cmd { std::string n; void apply(D &d) override { D e; e.t.push_back(std::make_unique<View>(n)); std::swap(d.t, e.t); } }; // expected-error {{'d.t' would keep a borrow of 'n', which its type does not show, and callers of 'apply' do not see it [weavec-safe:escape]}}
struct A12 final : Cmd { std::string n; void apply(D &d) override { auto f = [&] { d.t.push_back(std::make_unique<View>(n)); }; f(); } }; // expected-error {{'d.t' would keep a borrow of 'n', which its type does not show, and callers of 'apply' do not see it [weavec-safe:escape]}}
struct A13 final : Cmd { std::unique_ptr<Shape> n; void apply(D &d) override { d.t.push_back(std::move(n)); } };
struct A14 final : Cmd { std::string n; void apply(D &d) override { d.t.push_back(std::make_unique<View>("lit")); } };
void l1(D &d) { std::string n; D e; e.t.push_back(std::make_unique<View>(n)); std::swap(d, e); } // expected-error {{a borrow of 'n' is stored in 'd', which outlives it [weavec-safe:escape]}}
void l2(D &d) { std::string n; D e; e.t.push_back(std::make_unique<View>(n)); d = std::move(e); } // expected-error {{a borrow of 'n' is stored in 'd', which outlives it [weavec-safe:escape]}}
void l3(D &d) { std::string n; d.t.push_back(std::make_unique<View>(n)); } // expected-error {{a borrow of 'n' is stored in 'd.t', which outlives it [weavec-safe:escape]}}
void l4(D &d) { D e; e.t.push_back(std::make_unique<View>("x")); std::swap(d, e); }
void l5(D &d) { std::string n; D e; std::swap(d, e); (void)n.size(); }
void l6(D &d) { std::string n; put(d, n); } // expected-error {{a borrow of 'n' is stored in what 'put' keeps, which outlives it [weavec-safe:escape]}} // expected-error {{a borrow of 'n' is stored in 'd', which outlives it [weavec-safe:escape]}}
struct S { D own; std::string n; void a() { D e; std::swap(own, e); } void b(D &e) { std::swap(own, e); } void c() { put(own, n); } }; // expected-error {{what 'put' keeps would keep a borrow of 'n', which the same object owns and callers do not see kept [weavec-safe:escape]}} // expected-error {{'this' is kept by 'this->own', and 'c' only borrows it [weavec-safe:escape]}}
} // namespace w136
