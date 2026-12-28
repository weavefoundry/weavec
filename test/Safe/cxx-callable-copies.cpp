// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendments 156 and 157: a function that is given a callable by
// reference to `const` keeps no copy of it, not in what is made of it either (a
// binder, a functor, a list, a lambda that captured it). So its callers need
// not think of what its object could keep: `m->set(h)`.
#include <any>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <thread>
#include <weavec.h>
using H = std::function<bool(int)>;
struct M { virtual ~M() = default; virtual void set(const H &) = 0; };
struct M1 : M { H kept; void set(const H &h) override { kept = h; } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M2 : M { std::vector<std::function<void()>> v; void set(const H &h) override { v.push_back([h] { h(1); }); } }; // expected-error {{'this->v' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M3 : M { std::vector<std::function<void()>> v; void set(const H &h) override { v.push_back([&h] { h(1); }); } }; // expected-error {{the lambda is kept by 'this->v' and captures 'h' by reference [weavec-safe:escape]}}
struct M4 : M { H kept; explicit M4(H h) : kept(std::move(h)) {} void set(const H &) override {} };
struct M5 : M { std::any kept; void set(const H &h) override { kept = h; } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M6 : M { std::optional<H> kept; void set(const H &h) override { kept.emplace(h); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M7 : M { std::shared_ptr<H> kept; void set(const H &h) override { kept = std::make_shared<H>(h); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M8 : M { std::map<int, H> kept; void set(const H &h) override { kept[1] = h; } }; // expected-error {{'this->kept[1]' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M9 : M { std::map<int, H> kept; void set(const H &h) override { kept.emplace(1, h); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M10 : M { std::map<int, H> kept; void set(const H &h) override { kept.insert({1, h}); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M11 : M { H kept; void set(const H &h) override { H copy = h; kept = std::move(copy); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M12 : M { H kept; void set(const H &h) override { H copy = h; std::swap(kept, copy); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M13 : M { H kept; void set(const H &h) override { std::unique_ptr<M> m = std::make_unique<M4>(h); keep = std::move(m); } std::unique_ptr<M> keep; }; // expected-error {{'this->keep' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M14 : M { const H *kept = nullptr; void set(const H &h) override { kept = &h; } }; // expected-error {{the address of 'h' is kept by 'kept', and 'set' only borrows it [weavec-safe:escape]}} // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M15 : M { std::unique_ptr<M> m; void set(const H &h) override { m->set(h); } };
struct M16 : M { std::vector<H> kept; void set(const H &h) override { kept.assign(3, h); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M17 : M { std::vector<H> kept; void set(const H &h) override { kept = {h}; } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M18 : M { std::vector<H> kept; void set(const H &h) override { kept.insert(kept.end(), h); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M19 : M { std::function<void()> kept; void set(const H &h) override { kept = std::bind(h, 1); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M20 : M { struct P { H h; }; std::vector<P> kept; void set(const H &h) override { kept.push_back(P{h}); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M21 : M { struct P { H h; }; std::vector<P> kept; void set(const H &h) override { kept.emplace_back(h); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M22 : M { void take(H h) { kept = std::move(h); } H kept; void set(const H &h) override { take(h); } }; // expected-error {{what 'take' keeps would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M23 : M { void take(const H &WEAVEC_ESCAPES h) { kept = h; } H kept; void set(const H &h) override { take(h); } }; // expected-error {{the address of 'h' is kept by 'take', and 'set' only borrows it [weavec-safe:escape]}} // expected-error {{what 'take' keeps would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
void store_global(H h);
struct M24 : M { void set(const H &h) override { store_global(h); } }; // expected-error {{what 'store_global' keeps would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M25 : M { std::unique_ptr<H> kept; void set(const H &h) override { kept.reset(); kept = std::unique_ptr<H>(std::make_unique<H>(h)); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M26 : M { H kept; void set(const H &h) override { kept = [h](int i) { return h(i); }; } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M27 : M { H kept; void set(const H &h) override { auto f = [&](int i) { return h(i); }; kept = f; } }; // expected-error {{'f' is kept by 'this->kept' and captures 'h' by reference [weavec-safe:escape]}}
struct M28 : M { H kept; H make(const H &h) { return h; } void set(const H &h) override { kept = make(h); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M29 : M { H kept; void set(const H &h) override { kept = std::not_fn(h); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M30 : M { static H s; void set(const H &h) override { s = h; } }; // expected-error {{every thread can reach the global 's', and 'H' is not safe to share [weavec-safe:thread-share]}} // expected-error {{'s' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct M31 : M { H kept; void set(const H &h) override { kept = 1 ? h : H(); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct F { H h; bool operator()(int i) const { return h(i); } };
struct N1 : M { H kept; void set(const H &h) override { kept = F{h}; } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct N2 : M { H kept; void set(const H &h) override { F f{h}; kept = f; } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct N3 : M { H kept; void set(const H &h) override { kept = std::bind_front(h); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct N4 : M { std::function<bool()> kept; void set(const H &h) override { kept = [f = std::bind(h, 1)]() mutable { return f(); }; } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct N5 { std::function<void()> kept; void set(H h) { kept = std::bind(std::move(h), 1); } };
struct N6 { std::function<void()> kept; void set(const H &WEAVEC_ESCAPES h) { kept = std::bind(h, 1); } };
