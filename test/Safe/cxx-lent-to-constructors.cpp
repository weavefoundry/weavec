// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 157: WEAVEC_BORROWED on a parameter of a constructor: the
// object that is made keeps nothing of it, which the body, the members and the
// bases are checked for, and which callers go by.
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
struct O { std::string name; std::string_view view; std::vector<int> v; };
struct A { explicit A(const O &WEAVEC_BORROWED o) : p(&o) {} const O *p; }; // expected-error {{the address of 'o' is kept by 'p', and 'A' only borrows it [weavec-safe:escape]}} // expected-error {{a borrow of 'o' is kept here, and its function says that it is only lent [weavec-safe:escape]}} // expected-error {{a borrow of what 'o' holds is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct B { explicit B(const O &WEAVEC_BORROWED o) : r(o) {} const O &r; }; // expected-error {{a borrow of 'o' is kept here, and its function says that it is only lent [weavec-safe:escape]}} // expected-error {{a borrow of what 'o' holds is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct C { explicit C(const O &WEAVEC_BORROWED o) : s(o.name) {} std::string_view s; }; // expected-error {{a borrow of 'o.name' is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct D { explicit D(const O &WEAVEC_BORROWED o) : s(o.view) {} std::string_view s; }; // expected-error {{a borrow of what 'o.view' holds is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct E { explicit E(const O &WEAVEC_BORROWED o) { s = o.name; } std::string_view s; }; // expected-error {{a borrow of 'o.name' is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct F { explicit F(const O &WEAVEC_BORROWED o) { p = &o; } const O *p = nullptr; }; // expected-error {{the address of 'o' is kept by 'p', and 'F' only borrows it [weavec-safe:escape]}} // expected-error {{a borrow of 'o' is kept here, and its function says that it is only lent [weavec-safe:escape]}} // expected-error {{a borrow of what 'o' holds is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct G { explicit G(const O &WEAVEC_BORROWED o) { p = &o.v[0]; } const int *p = nullptr; }; // expected-error {{a borrow of 'o.v' is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct H { explicit H(const O &WEAVEC_BORROWED o) : v{o.name} {} std::vector<std::string_view> v; }; // expected-error {{a borrow of 'o.name' is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct I { explicit I(const O &WEAVEC_BORROWED o) { v.push_back(o.name); } std::vector<std::string_view> v; }; // expected-error {{a borrow of 'o.name' is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct J { explicit J(const O &WEAVEC_BORROWED o) : f([&o] { return o.v.size(); }) {} std::function<std::size_t()> f; }; // expected-error {{the lambda is kept by 'f' and captures 'o' by reference [weavec-safe:escape]}}
struct K : B { explicit K(const O &WEAVEC_BORROWED o) : B(o) {} }; // expected-error {{a borrow of 'o' is kept here, and its function says that it is only lent [weavec-safe:escape]}} // expected-error {{a borrow of what 'o' holds is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct L : C { explicit L(const O &WEAVEC_BORROWED o) : C(o) {} };
struct Base { explicit Base(const O &o) : r(o) {} const O &r; };
struct M : Base { explicit M(const O &WEAVEC_BORROWED o) : Base(o) {} }; // expected-error {{a borrow of 'o' is kept here, and its function says that it is only lent [weavec-safe:escape]}} // expected-error {{a borrow of what 'o' holds is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct N { explicit N(const O &WEAVEC_BORROWED o) : b(o) {} Base b; }; // expected-error {{a borrow of 'o' is kept here, and its function says that it is only lent [weavec-safe:escape]}} // expected-error {{a borrow of what 'o' holds is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct P { explicit P(const O &o, int) : r(&o) {} explicit P(const O &WEAVEC_BORROWED o) : P(o, 1) {} const O *r; }; // expected-error {{the address of 'o' is kept by 'r', and 'P' only borrows it [weavec-safe:escape]}} // expected-error {{a borrow of what 'o' holds is kept here, and its function says that it is only lent [weavec-safe:escape]}} // expected-error {{a borrow of 'o' is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct Q { explicit Q(std::string_view WEAVEC_BORROWED s) : v(s) {} std::string_view v; }; // expected-error {{the view 's' is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct R { explicit R(std::string_view WEAVEC_BORROWED s) : v(s) {} std::string v; };
struct S { explicit S(const O &WEAVEC_BORROWED o) : v(o.name), w(o.v), n(o.v.size()) {} std::string v; std::vector<int> w; std::size_t n; };
struct T { explicit T(const O &WEAVEC_BORROWED o) : b(std::make_unique<Base>(o)) {} std::unique_ptr<Base> b; }; // expected-error {{a borrow of what 'o' holds is kept here, and its function says that it is only lent [weavec-safe:escape]}} // expected-error {{a borrow of 'o' is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct U { explicit U(const O &WEAVEC_BORROWED o) { set(o); } void set(const O &WEAVEC_ESCAPES o) { p = &o; } const O *p = nullptr; }; // expected-error {{the address of 'o' is kept by 'set', and 'U' only borrows it [weavec-safe:escape]}} // expected-error {{a borrow of what 'o' holds is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct V { explicit V(const O &WEAVEC_BORROWED o); const O *p = nullptr; std::string_view s; };
int v() { V v(O{}); return v.s.size(); }
struct W { explicit W(std::string_view WEAVEC_BORROWED s); std::string_view v; };
std::size_t w() { W w(std::string("a")); return w.v.size(); }
