// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 171: a constructor whose parameter says WEAVEC_LIFETIMEBOUND may
// keep its address in the object it makes, and nowhere else; the object is then a
// borrow of it, however a container is told to make one.
#include <weavec.h>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
struct Options { std::string s; };
struct Hc { const Options *o; explicit Hc(const Options *WEAVEC_ESCAPES o) : o(o) {} };
struct H { const Options *o; };
static const Options *global_ = nullptr; // expected-error {{every thread can reach the global 'global_', and 'const Options *' is not safe to share [weavec-safe:thread-share]}}
struct Reg { const Options *last = nullptr; };
class A { const Options *q; public: explicit A(const Options &o WEAVEC_LIFETIMEBOUND) : q(&o) {} };
class B { const Options *q; public: explicit B(const Options &o WEAVEC_LIFETIMEBOUND) { q = &o; } };
class C { std::vector<const Options *> q; public: explicit C(const Options &o WEAVEC_LIFETIMEBOUND) { q.push_back(&o); } };
class D { std::unique_ptr<H> q; public: explicit D(const Options &o WEAVEC_LIFETIMEBOUND) : q(std::make_unique<H>()) { q->o = &o; } };
class E { std::unique_ptr<Hc> q; public: explicit E(const Options &o WEAVEC_LIFETIMEBOUND) : q(std::make_unique<Hc>(&o)) {} };
class F { std::optional<H> q; public: explicit F(const Options &o WEAVEC_LIFETIMEBOUND) { q.emplace(&o); } };
class G { public: explicit G(const Options &o WEAVEC_LIFETIMEBOUND) { global_ = &o; } }; // expected-error {{the address of 'o' is kept by 'global_', and 'G' only borrows it [weavec-safe:escape]}}
class I { Reg *r; public: explicit I(Reg &WEAVEC_ESCAPES reg, const Options &o WEAVEC_LIFETIMEBOUND) : r(&reg) { r->last = &o; } }; // expected-error {{the address of 'o' is kept by 'r->last', and 'I' only borrows it [weavec-safe:escape]}}
class J { public: explicit J(Reg &reg, const Options &o WEAVEC_LIFETIMEBOUND) { reg.last = &o; } }; // expected-error {{the address of 'o' is kept by 'reg.last', and 'J' only borrows it [weavec-safe:escape]}}
class K { std::shared_ptr<H> q; public: K(std::shared_ptr<H> h, const Options &o WEAVEC_LIFETIMEBOUND) : q(h) { q->o = &o; } }; // expected-error {{the address of 'o' is kept by 'q->o', and 'K' only borrows it [weavec-safe:escape]}}
class L { int n; public: static int put(const Options *WEAVEC_ESCAPES o); explicit L(const Options &o WEAVEC_LIFETIMEBOUND) : n(put(&o)) {} }; // expected-error {{the address of 'o' is kept by 'put', and 'L' only borrows it [weavec-safe:escape]}}
template <class T> T back() { Options o; return T(o); }
A a1() { Options o; return A(o); } // expected-error {{'A(o)' holds a borrow of 'o' and is returned [weavec-safe:escape]}}
B a2() { Options o; return B(o); } // expected-error {{'B(o)' holds a borrow of 'o' and is returned [weavec-safe:escape]}}
C a3() { Options o; return C(o); } // expected-error {{'C(o)' holds a borrow of 'o' and is returned [weavec-safe:escape]}}
D a4() { Options o; return D(o); } // expected-error {{'D(o)' holds a borrow of 'o' and is returned [weavec-safe:escape]}}
E a5() { Options o; return E(o); } // expected-error {{'E(o)' holds a borrow of 'o' and is returned [weavec-safe:escape]}}
F a6() { Options o; return F(o); } // expected-error {{'F(o)' holds a borrow of 'o' and is returned [weavec-safe:escape]}}
void b1(std::vector<A> &v) { Options o; v.emplace_back(o); } // expected-error {{a borrow of 'o' is stored in 'v', which outlives it [weavec-safe:escape]}}
void b2(std::vector<std::pair<int, A>> &v) { Options o; v.emplace_back(1, o); } // expected-error {{a borrow of 'o' is stored in 'v', which outlives it [weavec-safe:escape]}}
void b3(std::map<int, A> &v) { Options o; v.try_emplace(1, o); } // expected-error {{a borrow of 'o' is stored in 'v', which outlives it [weavec-safe:escape]}}
void b4(std::optional<A> &v) { Options o; v.emplace(o); } // expected-error {{a borrow of 'o' is stored in 'v', which outlives it [weavec-safe:escape]}}
void b5(std::vector<std::unique_ptr<A>> &v) { Options o; v.push_back(std::make_unique<A>(o)); } // expected-error {{a borrow of 'o' is stored in 'v', which outlives it [weavec-safe:escape]}}
void ok() { Options o; A a(o); std::vector<A> v; v.emplace_back(o); C c(o); }
void ok2(const Options &o) { A a(o); std::vector<A> v; v.emplace_back(o); C c(o); }
void b6(std::vector<A> &v, const Options &o) { v.emplace_back(o); } // expected-error {{the address of 'o' is kept by 'v', and 'b6' only borrows it [weavec-safe:escape]}}
struct M { A a; explicit M(const Options &o) : a(o) {} }; // expected-error {{the address of 'o' is kept by 'a', and 'M' only borrows it [weavec-safe:escape]}}
struct M2 { A a; explicit M2(const Options &o WEAVEC_LIFETIMEBOUND) : a(o) {} };
M2 m2() { Options o; return M2(o); } // expected-error {{'M2(o)' holds a borrow of 'o' and is returned [weavec-safe:escape]}}
class KA { std::shared_ptr<H> q; public: KA(std::shared_ptr<H> h, const Options &o) : q(h) { q->o = &o; } }; // expected-error {{the address of 'o' is kept by 'q->o', and 'KA' only borrows it [weavec-safe:escape]}}
class K2 { std::shared_ptr<H> q; public: K2(std::shared_ptr<H> h) : q(h) { } void set(const Options &o) { q->o = &o; } }; // expected-error {{the address of 'o' is kept by 'q->o', and 'set' only borrows it [weavec-safe:escape]}}
class K3 { std::unique_ptr<H> q; public: K3(const Options &o) { q->o = &o; } }; // expected-error {{the address of 'o' is kept by 'q->o', and 'K3' only borrows it [weavec-safe:escape]}}
