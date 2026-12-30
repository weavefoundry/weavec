// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 236: what the callables hold that an object of a class
// with virtual functions was made from goes where the object, or its owner, does.
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>

namespace n1 {
struct Options { std::string name; std::function<void(int)> on; };
class B1 { public: explicit B1(const Options &o); void go() const; virtual ~B1() = default; private: Options kept_; };
class B2 { public: virtual ~B2() = default; explicit B2(const Options &o) : kept_(o) {} void go() const { kept_.on(1); } private: Options kept_; };
class B3 { public: explicit B3(Options o); void go() const; virtual ~B3() = default; private: Options kept_; };
class B4 { public: explicit B4(const Options &o); void go() const; virtual ~B4() = default; private: std::string name_; };
class B5 { public: virtual ~B5() = default; explicit B5(const Options &o); private: std::vector<std::function<void()>> all_; };
B1 a1() { int n = 0; Options o{"a", [&](int i) { n += i; }}; return B1(o); } // expected-error {{'B1(o)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
B2 a2() { int n = 0; Options o{"a", [&](int i) { n += i; }}; return B2(o); } // expected-error {{'B2(o)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
B3 a3() { int n = 0; Options o{"a", [&](int i) { n += i; }}; return B3(o); } // expected-error {{a borrow of 'n' is stored in what 'B3' keeps, which outlives it [weavec-safe:escape]}} // expected-error {{'B3(o)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
B4 a4() { int n = 0; Options o{"a", [&](int i) { n += i; }}; return B4(o); }
B5 a5() { int n = 0; Options o{"a", [&](int i) { n += i; }}; return B5(o); } // expected-error {{'B5(o)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
void b1() { int n = 0; Options o{"a", [&](int i) { n += i; }}; B1 b(o); b.go(); }
B1 b2() { int n = 0; Options o{"a", [&](int i) { n += i; }}; B1 b(o); return b; } // expected-error {{'b' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
B3 b3() { int n = 0; Options o{"a", [&](int i) { n += i; }}; B3 b(o); return b; } // expected-error {{'b' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
void b4(std::vector<B1> &all) { int n = 0; Options o{"a", [&](int i) { n += i; }}; all.push_back(B1(o)); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void b5(std::vector<B1> &all) { int n = 0; Options o{"a", [&](int i) { n += i; }}; all.emplace_back(o); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
B1 b6(const Options &o) { return B1(o); }
std::unique_ptr<B1> b7() { int n = 0; Options o{"a", [&](int i) { n += i; }}; return std::make_unique<B1>(o); } // expected-error {{'std::make_unique<B1>(o)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
int b8() { Options o; B1 *p = nullptr; std::optional<B1> b; { int n = 0; o.on = [&](int i) { n += i; }; b.emplace(o); } b->go(); return 0; } // expected-error {{'b' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
struct Any { virtual ~Any() = default; virtual void go() = 0; };
struct D1 : Any { explicit D1(const Options &o); void go() override; Options kept; };
struct D2 : Any { explicit D2(const Options &o) : kept(o) {} void go() override { kept.on(1); } Options kept; };
std::unique_ptr<Any> c1() { int n = 0; Options o{"a", [&](int i) { n += i; }}; return std::make_unique<D1>(o); } // expected-error {{'std::make_unique<D1>(o)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
std::unique_ptr<Any> c2() { int n = 0; Options o{"a", [&](int i) { n += i; }}; return std::make_unique<D2>(o); } // expected-error {{'std::make_unique<D2>(o)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
void c3(std::vector<std::unique_ptr<Any>> &all) { int n = 0; Options o{"a", [&](int i) { n += i; }}; all.push_back(std::make_unique<D1>(o)); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void c4(std::vector<std::unique_ptr<Any>> &all) { int n = 0; Options o{"a", [&](int i) { n += i; }}; all.push_back(std::make_unique<D2>(o)); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void c5() { int n = 0; Options o{"a", [&](int i) { n += i; }}; std::vector<std::unique_ptr<Any>> all; all.push_back(std::make_unique<D2>(o)); all[0]->go(); }
} // namespace n1
namespace n2 {
class B { public: explicit B(std::function<void()> f); virtual ~B() = default; void go() const; private: std::function<void()> kept_; };
struct Any { virtual ~Any() = default; virtual void go() = 0; };
struct D : Any { explicit D(std::function<void()> f) : kept(std::move(f)) {} void go() override { kept(); } std::function<void()> kept; };
void a1() { std::optional<B> b; { int n = 0; b.emplace([&] { ++n; }); } b->go(); } // expected-error {{'b' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a2() { std::optional<B> b; { int n = 0; b = B([&] { ++n; }); } b->go(); } // expected-error {{the lambda is kept by what 'B' keeps and captures 'n' by reference [weavec-safe:escape]}} // expected-error {{'b' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a3() { std::vector<B> b; { int n = 0; b.push_back(B([&] { ++n; })); } b[0].go(); } // expected-error {{the lambda is kept by what 'B' keeps and captures 'n' by reference [weavec-safe:escape]}} // expected-error {{'b' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a4() { std::unique_ptr<Any> b; { int n = 0; b = std::make_unique<D>([&] { ++n; }); } b->go(); } // expected-error {{'b' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a5() { std::vector<std::unique_ptr<Any>> b; { int n = 0; b.push_back(std::make_unique<D>([&] { ++n; })); } b[0]->go(); } // expected-error {{'b' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a6() { std::vector<std::unique_ptr<Any>> b; { int n = 0; auto d = std::make_unique<D>([&] { ++n; }); b.push_back(std::move(d)); } b[0]->go(); } // expected-error {{'b' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
} // namespace n2
