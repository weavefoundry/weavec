// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 239: what a member function fills from what its object
// refers to is of a part of that, and what the object names as `const` is not
// changed through what it filled.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>

namespace n1 {
using Rows = std::vector<std::string>;
struct Cmd { virtual ~Cmd() = default; virtual void go() = 0; };
struct Show : Cmd { explicit Show(std::string_view t) : t_(t) {} void go() override {} std::string_view t_; };
struct Batch { std::vector<std::unique_ptr<Cmd>> all; };
class Menu { public: explicit Menu(const Rows &r WEAVEC_LIFETIMEBOUND) : r_(r), c_(std::make_unique<Show>(r[0])) {} void go() const; private: const Rows &r_; std::unique_ptr<Cmd> c_; };
class F1 { public: explicit F1(const Rows &r) : r_(r) {} void fill(Batch &b) const WEAVEC_ESCAPES; private: const Rows &r_; };
class F2 { public: explicit F2(Rows &r) : r_(r) {} void fill(Batch &b) const WEAVEC_ESCAPES; private: Rows &r_; };
class F3 { public: explicit F3(const Rows &r); void fill(Batch &b) const WEAVEC_ESCAPES; private: const Rows &r_; };
void a1() { Rows r{"a"}; Menu m(r); F1 f(r); Batch b; f.fill(b); m.go(); }
void a2() { Rows r{"a"}; Menu m(r); F2 f(r); Batch b; f.fill(b); m.go(); } // expected-error {{'m' points into 'r', which the call to 'fill' may reach through 'b' [weavec-safe:stale-borrow]}} // expected-error {{'b' points into 'r', which the call to 'fill' may reach through its object [weavec-safe:stale-borrow]}}
void a3() { Rows r{"a"}; Menu m(r); F3 f(r); Batch b; f.fill(b); m.go(); }
void a4() { Rows r{"a"}; F1 f(r); Batch b; f.fill(b); r.clear(); b.all[0]->go(); } // expected-error {{'b' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void a5() { Rows r{"a"}; F3 f(r); Batch b; f.fill(b); r.clear(); b.all[0]->go(); } // expected-error {{'b' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
} // namespace n1
namespace n2 {
using Rows = std::vector<std::string>;
struct V { std::string_view v; };
struct Bag { std::vector<V> all; std::map<std::string, std::string_view> names; std::string_view last; const std::string *p = nullptr; };
struct WR { Rows *rows; };
class G1 { public: explicit G1(Rows &r) : r_(r) {} void fill(Bag &b) const { b.all.push_back({r_[0]}); } private: Rows &r_; };
class G2 { public: explicit G2(Rows &r) : r_(r) {} void fill(Bag &b) const { for (const auto &s : r_) b.names.emplace(s, s); } private: Rows &r_; };
class G3 { public: explicit G3(Rows &r) : r_(r) {} void fill(Bag &b) const { b.last = r_.front(); } private: Rows &r_; };
class G4 { public: explicit G4(Rows &r) : r_(r) {} void fill(Bag &b) const; private: Rows &r_; };
class G5 { public: explicit G5(const Rows &r) : r_(r) {} void fill(Bag &b) const { helper(b); } private: void helper(Bag &b) const { b.last = r_.front(); } const Rows &r_; };
class G6 { public: explicit G6(Rows &r) : r_(r) {} void fill(std::vector<WR> &b) const { b.push_back({&r_}); } private: Rows &r_; };
class G7 { public: explicit G7(Rows *WEAVEC_ESCAPES r) : r_(r) {} void fill(Bag &b) const { b.last = r_->front(); } private: Rows *r_; };
class G8 { public: explicit G8(std::string_view s) : s_(s) {} void fill(Bag &b) const { b.last = s_.substr(1); } private: std::string_view s_; };
class G9 { public: explicit G9(Rows &r) : r_(r) {} void count(std::vector<std::size_t> &b) const { b.push_back(r_.size()); } private: Rows &r_; };
void a1() { Rows r{"a"}; G1 g(r); Bag b; g.fill(b); r.clear(); if (!b.all.empty()) b.all[0].v = {}; auto n = b.all.size(); (void)n; } // expected-error {{'b' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void a2() { Rows r{"a"}; G2 g(r); Bag b; g.fill(b); r.push_back("b"); auto n = b.names.size(); (void)n; } // expected-error {{'b' points into 'r', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void a3() { Rows r{"a"}; G3 g(r); Bag b; g.fill(b); r.clear(); auto n = b.last.size(); (void)n; } // expected-error {{'b' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void a4() { Rows r{"a"}; G4 g(r); Bag b; g.fill(b); r.clear(); auto n = b.last.size(); (void)n; } // expected-error {{'b' points into 'r', which the call to 'fill' may reach through its object [weavec-safe:stale-borrow]}}
void a5() { Rows r{"a"}; G5 g(r); Bag b; g.fill(b); r.clear(); auto n = b.last.size(); (void)n; } // expected-error {{'b' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void a6() { Rows r{"a"}; G6 g(r); std::vector<WR> b; g.fill(b); r.clear(); b[0].rows->push_back("x"); }
void a7() { Rows r{"a"}; G7 g(&r); Bag b; g.fill(b); r.clear(); auto n = b.last.size(); (void)n; } // expected-error {{'b' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void a8() { std::string r{"ab"}; G8 g(r); Bag b; g.fill(b); r.clear(); auto n = b.last.size(); (void)n; } // expected-error {{'b' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void a9() { Rows r{"a"}; G9 g(r); std::vector<std::size_t> b; g.count(b); r.clear(); g.count(b); }
void b1() { Rows r{"a"}; G1 g(r); Bag b; g.fill(b); g.fill(b); auto n = b.all[0].v.size(); (void)n; }
void b2() { Rows r{"a"}; G4 g(r); Bag b; g.fill(b); g.fill(b); auto n = b.last.size(); (void)n; } // expected-error {{'b' points into 'r', which the call to 'fill' may reach through its object [weavec-safe:stale-borrow]}}
void b3() { Rows r{"a"}; std::string_view x = r[0]; G5 g(r); Bag b; g.fill(b); auto n = x.size() + b.last.size(); (void)n; }
void b4() { Rows r{"a"}; { G5 g(r); Bag b; g.fill(b); } r.clear(); }
Bag b5() { Rows r{"a"}; G5 g(r); Bag b; g.fill(b); return b; } // expected-error {{what is returned points into 'r', which does not outlive the function [weavec-safe:escape]}}
Bag b6(const Rows &r WEAVEC_LIFETIMEBOUND) { G5 g(r); Bag b; g.fill(b); return b; }
Bag b7(const Rows &r) { G5 g(r); Bag b; g.fill(b); return b; }
} // namespace n2
namespace n3 {
using Rows = std::vector<std::string>;
struct Bag { std::string_view last; };
class G { public: explicit G(Rows *WEAVEC_ESCAPES r) : r_(r) {} std::string_view first() const { return r_->front(); } void fill(Bag &b) const { b.last = r_->front(); } private: Rows *r_; };
void a1() { Rows r{"a"}; G g(&r); auto x = g.first(); r.clear(); auto n = x.size(); (void)n; } // expected-error {{'x' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void a2() { Rows r{"a"}; G g(&r); Bag b; g.fill(b); r.clear(); auto n = b.last.size(); (void)n; } // expected-error {{'b' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
} // namespace n3
