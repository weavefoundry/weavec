// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0048 amendment 33: the address of a part of a parameter, found through a
// view of it, a structured binding, an algorithm or a lambda.
#include <algorithm>
#include <array>
#include <functional>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <tuple>
#include <variant>
#include <vector>
using A = std::array<std::string, 2>;
struct T { std::string a, b; };
void d1(std::vector<const std::string *> &a, const A &s) { for (auto &x : s) a.push_back(&x); } // expected-error {{the address of 's' is kept by 'push_back', and 'd1' only borrows it [weavec-safe:escape]}}
void d2(std::vector<const std::string *> &a, const A &s) { std::ranges::transform(s, std::back_inserter(a), [](const std::string &x) { return &x; }); } // expected-error {{the address of 's' is kept by 'std::back_inserter(a)', and 'd2' only borrows it [weavec-safe:escape]}}
void d3(std::vector<const std::string *> &a, const T &s) { a.push_back(&s.b); } // expected-error {{the address of 's' is kept by 'push_back', and 'd3' only borrows it [weavec-safe:escape]}}
void d4(std::vector<const std::string *> &a, const std::string (&s)[2]) { for (auto &x : s) a.push_back(&x); } // expected-error {{the address of 's' is kept by 'push_back', and 'd4' only borrows it [weavec-safe:escape]}}
void d5(std::vector<const std::string *> &a, const A &s) { for (std::size_t i = 0; i < 2; ++i) a.push_back(&s[i]); } // expected-error {{the address of 's' is kept by 'push_back', and 'd5' only borrows it [weavec-safe:escape]}}
void d6(std::vector<const std::string *> &a, const A &s) { std::transform(s.begin(), s.end(), std::back_inserter(a), [](const std::string &x) { return &x; }); } // expected-error {{the address of 's' is kept by 'std::back_inserter(a)', and 'd6' only borrows it [weavec-safe:escape]}}
void d7(std::vector<const std::string *> &a, const A &s) { for (auto it = s.begin(); it != s.end(); ++it) a.push_back(&*it); } // expected-error {{the address of 's' is kept by 'push_back', and 'd7' only borrows it [weavec-safe:escape]}}
void d8(std::vector<const std::string *> &a, const A &s) { auto it = std::ranges::find(s, "x"); if (it != s.end()) a.push_back(&*it); } // expected-error {{the address of 's' is kept by 'push_back', and 'd8' only borrows it [weavec-safe:escape]}}
void d9(std::vector<const std::string *> &a, const A &s) { const auto &[x, y] = s; a.push_back(&x); } // expected-error {{the address of 's' is kept by 'push_back', and 'd9' only borrows it [weavec-safe:escape]}}
void e1(std::vector<const std::string *> &a, const T &s) { const auto &[x, y] = s; a.push_back(&x); } // expected-error {{the address of 's' is kept by 'push_back', and 'e1' only borrows it [weavec-safe:escape]}}
void e2(std::vector<const std::string *> &a, const std::pair<std::string, int> &s) { a.push_back(&s.first); } // expected-error {{the address of 's' is kept by 'push_back', and 'e2' only borrows it [weavec-safe:escape]}}
void e3(std::vector<const std::string *> &a, const std::pair<std::string, int> &s) { a.push_back(&std::get<0>(s)); } // expected-error {{the address of 's' is kept by 'push_back', and 'e3' only borrows it [weavec-safe:escape]}}
void e4(std::vector<const std::string *> &a, const A &s) { a.push_back(s.data()); } // expected-error {{the address of 's' is kept by 'push_back', and 'e4' only borrows it [weavec-safe:escape]}}
void e5(std::vector<const std::string *> &a, const A &s) { const std::string *p = &s[0]; a.push_back(p); } // expected-error {{the address of 's' is kept by 'push_back', and 'e5' only borrows it [weavec-safe:escape]}}
void e6(std::vector<const std::string *> &a, const A &s) { const std::string &p = s[0]; a.push_back(&p); } // expected-error {{the address of 's' is kept by 'push_back', and 'e6' only borrows it [weavec-safe:escape]}}
void e7(std::vector<const std::string *> &a, const A &s) { std::ranges::for_each(s, [&](const std::string &x) { a.push_back(&x); }); } // expected-error {{the address of 's' is kept by 'a', and 'e7' only borrows it [weavec-safe:escape]}}
void e8(std::vector<const std::string *> &a) { A s; std::ranges::for_each(s, [&](const std::string &x) { a.push_back(&x); }); } // expected-error {{a borrow of 's' is stored in 'a', which outlives it [weavec-safe:escape]}}
void e9(std::vector<const std::string *> &a) { A s; for (auto &x : s) a.push_back(&x); } // expected-error {{a borrow of 's' is stored in 'a', which outlives it [weavec-safe:escape]}}
void f1(std::vector<const std::string *> &a) { A s; std::ranges::transform(s, std::back_inserter(a), [](const std::string &x) { return &x; }); } // expected-error {{a borrow of 's' is stored in 'std::back_inserter(a)', which outlives it [weavec-safe:escape]}}
using P = std::vector<const std::string *>;
void g1(P &a, const A &s) { std::span<const std::string> v(s); a.push_back(&v[0]); } // expected-error {{the address of 's' is kept by 'push_back', and 'g1' only borrows it [weavec-safe:escape]}}
void g2(P &a, const A &s) { for (auto &x : std::span(s)) a.push_back(&x); } // expected-error {{the address of 's' is kept by 'push_back', and 'g2' only borrows it [weavec-safe:escape]}}
void g3(P &a, const A &s) { for (auto &x : s | std::views::reverse) a.push_back(&x); } // expected-error {{the address of 's' is kept by 'push_back', and 'g3' only borrows it [weavec-safe:escape]}}
void g4(P &a, const A &s) { for (auto &x : s | std::views::filter([](const std::string &x) { return !x.empty(); })) a.push_back(&x); } // expected-error {{the address of 's' is kept by 'push_back', and 'g4' only borrows it [weavec-safe:escape]}}
void g5(P &a, const A &s) { a.push_back(&*std::max_element(s.begin(), s.end())); } // expected-error {{the address of 's' is kept by 'push_back', and 'g5' only borrows it [weavec-safe:escape]}}
void g6(P &a, const A &s) { a.push_back(&*std::ranges::max_element(s)); } // expected-error {{the address of 's' is kept by 'push_back', and 'g6' only borrows it [weavec-safe:escape]}}
void g7(P &a, const std::string &s, const std::string &t) { a.push_back(&std::max(s, t)); } // expected-error {{the address of 's' is kept by 'push_back', and 'g7' only borrows it [weavec-safe:escape]}} // expected-error {{the address of 't' is kept by 'push_back', and 'g7' only borrows it [weavec-safe:escape]}}
void g8(P &a, const std::string &s, const std::string &t) { a.push_back(&std::ranges::max(s, t)); } // expected-error {{the address of 's' is kept by 'push_back', and 'g8' only borrows it [weavec-safe:escape]}} // expected-error {{the address of 't' is kept by 'push_back', and 'g8' only borrows it [weavec-safe:escape]}}
void g9(P &a, const std::string &s, const std::string &t) { a.push_back(s.empty() ? &t : &s); } // expected-error {{the address of 's' is kept by 'push_back', and 'g9' only borrows it [weavec-safe:escape]}} // expected-error {{the address of 't' is kept by 'push_back', and 'g9' only borrows it [weavec-safe:escape]}}
void h1(P &a, const std::optional<std::string> &s) { a.push_back(&*s); } // expected-error {{the address of 's' is kept by 'push_back', and 'h1' only borrows it [weavec-safe:escape]}}
void h2(P &a, const std::optional<std::string> &s) { a.push_back(&s.value()); } // expected-error {{the address of 's' is kept by 'push_back', and 'h2' only borrows it [weavec-safe:escape]}}
void h3(P &a, const std::variant<std::string> &s) { a.push_back(&std::get<0>(s)); } // expected-error {{the address of 's' is kept by 'push_back', and 'h3' only borrows it [weavec-safe:escape]}}
void h4(P &a, const std::variant<std::string> &s) { a.push_back(std::get_if<0>(&s)); } // expected-error {{the address of 's' is kept by 'push_back', and 'h4' only borrows it [weavec-safe:escape]}}
void h5(P &a, const std::tuple<std::string> &s) { auto &[x] = s; a.push_back(&x); } // expected-error {{the address of 's' is kept by 'push_back', and 'h5' only borrows it [weavec-safe:escape]}}
void h6(P &a, const std::tuple<std::string> &s) { a.push_back(&std::get<0>(s)); } // expected-error {{the address of 's' is kept by 'push_back', and 'h6' only borrows it [weavec-safe:escape]}}
void h7(P &a, const std::tuple<std::string> &s) { std::apply([&](const std::string &x) { a.push_back(&x); }, s); } // expected-error {{the address of 's' is kept by 'a', and 'h7' only borrows it [weavec-safe:escape]}}
void h8(P &a, const std::variant<std::string> &s) { std::visit([&](const std::string &x) { a.push_back(&x); }, s); } // expected-error {{the address of 's' is kept by 'a', and 'h8' only borrows it [weavec-safe:escape]}}
void h9(P &a, const std::string &s) { a.push_back(std::addressof(s)); } // expected-error {{the address of 's' is kept by 'push_back', and 'h9' only borrows it [weavec-safe:escape]}}
void i1(P &a, const std::string &s) { const std::string *const p[] = {&s}; a.push_back(p[0]); } // expected-error {{the address of 's' is kept by 'push_back', and 'i1' only borrows it [weavec-safe:escape]}}
void i2(P &a, const std::string &s) { std::vector<const std::string *> p{&s}; a = p; } // expected-error {{the address of 's' is kept by 'a', and 'i2' only borrows it [weavec-safe:escape]}}
void i3(P &a, const std::string &s) { std::vector<const std::string *> p{&s}; a.push_back(p[0]); } // expected-error {{the address of 's' is kept by 'push_back', and 'i3' only borrows it [weavec-safe:escape]}}
void i4(P &a, const std::string &s) { std::vector<const std::string *> p{&s}; for (auto *q : p) a.push_back(q); } // expected-error {{the address of 's' is kept by 'push_back', and 'i4' only borrows it [weavec-safe:escape]}}
void i5(P &a, const std::string &s) { std::vector<const std::string *> p{&s}; a.insert(a.end(), p.begin(), p.end()); } // expected-error {{the address of 's' is kept by 'a', and 'i5' only borrows it [weavec-safe:escape]}}
void i6(P &a, const std::string &s) { auto f = [&]() -> const std::string & { return s; }; a.push_back(&f()); } // expected-error {{the address of 's' is kept by 'push_back', and 'i6' only borrows it [weavec-safe:escape]}}
void i7(P &a, const std::string &s) { std::reference_wrapper<const std::string> r(s); a.push_back(&r.get()); } // expected-error {{the address of 's' is kept by 'push_back', and 'i7' only borrows it [weavec-safe:escape]}}
void i8(P &a, const std::vector<std::string> &s) { a.push_back(&s[0]); }

void j1(P &a, const std::vector<std::string> &s) { for (const auto &x : s | std::views::reverse) a.push_back(&x); }
void v3(P &a, const A &s) { auto v = s | std::views::reverse; a.push_back(&*v.begin()); } // expected-error {{the address of 's' is kept by 'push_back', and 'v3' only borrows it [weavec-safe:escape]}}
void v4(P &a, const A &s) { auto v = s | std::views::reverse; auto i = v.begin(); a.push_back(&*i); } // expected-error {{the address of 's' is kept by 'push_back', and 'v4' only borrows it [weavec-safe:escape]}}
void v5(P &a, const A &s) { auto i = s.rbegin(); a.push_back(&*i); } // expected-error {{the address of 's' is kept by 'push_back', and 'v5' only borrows it [weavec-safe:escape]}}
void v6(P &a, const A &s) { std::ranges::ref_view v(s); auto i = v.begin(); a.push_back(&*i); } // expected-error {{the address of 's' is kept by 'push_back', and 'v6' only borrows it [weavec-safe:escape]}}
void v7(P &a, const A &s) { auto v = std::views::all(s); auto i = v.begin(); a.push_back(&*i); } // expected-error {{the address of 's' is kept by 'push_back', and 'v7' only borrows it [weavec-safe:escape]}}
void v8(P &a, const A &s) { std::ranges::reverse_view v{std::ranges::ref_view(s)}; auto i = v.begin(); a.push_back(&*i); } // expected-error {{the address of 's' is kept by 'push_back', and 'v8' only borrows it [weavec-safe:escape]}}
struct R { int v; };
using Q = std::vector<const R *>;
using B = std::array<R, 4>;
Q q1() { B b{}; Q q; for (const R &r : std::span(b)) q.push_back(&r); return q; } // expected-error {{'q' holds a borrow of 'b' and is returned [weavec-safe:escape]}}
Q q2() { B b{}; Q q; for (const R &r : b | std::views::reverse) q.push_back(&r); return q; } // expected-error {{'q' holds a borrow of 'b' and is returned [weavec-safe:escape]}}
Q q3() { B b{}; Q q; const auto &[x, y, z, w] = b; q.push_back(&x); return q; } // expected-error {{'q' holds a borrow of 'b' and is returned [weavec-safe:escape]}}
Q q4() { B b{}; Q q; auto it = std::ranges::find_if(b, [](const R &r) { return r.v == 0; }); if (it != b.end()) q.push_back(&*it); return q; } // expected-error {{'q' holds a borrow of 'b' and is returned [weavec-safe:escape]}}
Q q5() { R b{}; Q q; auto f = [&]() -> R & { return b; }; q.push_back(&f()); return q; } // expected-error {{'q' holds a borrow of 'b' and is returned [weavec-safe:escape]}}
Q q6() { R b{}; Q q; std::reference_wrapper<R> r(b); q.push_back(&r.get()); return q; } // expected-error {{'q' holds a borrow of 'b' and is returned [weavec-safe:escape]}}
