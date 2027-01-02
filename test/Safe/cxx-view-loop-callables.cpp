// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0053, amendment 101: what a step of a view may change is read through what
// its callable captures: an object, a span, a function pointer, a callable or a
// copy of another lambda, which changes what that lambda's body changes.

#include <functional>
#include <ranges>
#include <span>
#include <string>
#include <vector>
using Cells = std::vector<int>;
void use(const auto &...);
struct Holder { std::vector<Cells> &rows; void clear() const; };
struct Span { std::span<std::string> all; };
auto a(const Holder &h) { return std::views::iota(0, 3) | std::views::transform([h](int i) { h.clear(); return i; }); }
auto b(Holder h) { return std::views::iota(0, 3) | std::views::transform([h](int i) { h.rows.clear(); return i; }); }
auto c(Span s) { return std::views::iota(0, 3) | std::views::transform([s](int i) { s.all[0] = "a string that is not a short one"; return i; }); }
auto d(void (*f)(std::vector<Cells> &), std::vector<Cells> &rows) { return std::views::iota(0, 3) | std::views::transform([f, &rows](int i) { f(rows); return i; }); }
auto e(const std::vector<Cells> &rows) { return std::views::iota(0, 3) | std::views::transform([&rows](int i) { return rows.at(0).at(i); }); }
void A(std::vector<Cells> &rows) { auto v = a(Holder{rows}); const Cells &r = rows.front(); for (int x : v) use(r, x); } // expected-error {{'r' was taken from 'rows' before a step of the loop over 'v', whose callable may change 'rows' [weavec-safe:stale-borrow]}}
void B(std::vector<Cells> &rows) { auto v = b(Holder{rows}); const Cells &r = rows.front(); for (int x : v) use(r, x); } // expected-error {{'r' was taken from 'rows' before a step of the loop over 'v', whose callable may change 'rows' [weavec-safe:stale-borrow]}}
void C(std::vector<std::string> &rows) { auto v = c(Span{rows}); std::string_view r = rows.front(); for (int x : v) use(r, x); } // expected-error {{'r' was taken from 'rows' before a step of the loop over 'v', whose callable may change 'rows' [weavec-safe:stale-borrow]}}
void D(std::vector<Cells> &rows, void (*f)(std::vector<Cells> &)) { auto v = d(f, rows); const Cells &r = rows.front(); for (int x : v) use(r, x); } // expected-error {{'r' was taken from 'rows' before a step of the loop over 'v', whose callable may change 'rows' [weavec-safe:stale-borrow]}}
void E(std::vector<Cells> &rows) { auto v = e(rows); const Cells &r = rows.front(); for (int x : v) use(r, x); }
template <class F> auto G(F f) { return std::views::iota(0, 3) | std::views::transform([f](int i) { return f(i); }); }
void H(std::vector<Cells> &rows) { auto v = G([&rows](int i) { rows.clear(); return i; }); const Cells &r = rows.front(); for (int x : v) use(r, x); } // expected-error {{'r' was taken from 'rows' before a step of the loop over 'v', whose callable may change 'rows' [weavec-safe:stale-borrow]}}
void I(std::vector<Cells> &rows) { auto v = G([&rows](int i) { return rows.at(0).at(i); }); const Cells &r = rows.front(); for (int x : v) use(r, x); }
auto J(std::function<int(int)> f) { return std::views::iota(0, 3) | std::views::transform([f](int i) { return f(i); }); }
void K(std::vector<Cells> &rows) { auto v = J([&rows](int i) { rows.clear(); return i; }); const Cells &r = rows.front(); for (int x : v) use(r, x); } // expected-error {{'r' was taken from 'rows' before a step of the loop over 'v', whose callable may change 'rows' [weavec-safe:stale-borrow]}}
