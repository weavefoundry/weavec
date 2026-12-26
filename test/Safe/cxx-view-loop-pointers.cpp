// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0053, amendment 101: a step of a view whose lambda writes through a
// pointer, an iterator, a span or a reference changes what they point to.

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
struct It { std::vector<Cells>::iterator at; };
struct Wrap { std::vector<Cells> *rows; };
void p1(std::vector<Cells> &rows) { auto *p = &rows; const Cells &r = rows.front(); for (int x : std::views::iota(0, 3) | std::views::transform([p](int i) { p->clear(); return i; })) use(r, x); } // expected-error {{'r' was taken from 'rows' before the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}}
void p2(std::vector<Cells> &rows) { auto *p = &rows; const Cells &r = rows.front(); for (int x : std::views::iota(0, 3) | std::views::transform([&p](int i) { p->clear(); return i; })) use(r, x); } // expected-error {{'r' was taken from 'rows' before the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}}
void p3(std::vector<std::string> &rows) { auto it = rows.begin(); std::string_view r = rows.front(); for (int x : std::views::iota(0, 3) | std::views::transform([it](int i) { *it = "a string that is not a short one"; return i; })) use(r, x); } // expected-error {{'r' was taken from 'rows' before the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}}
void p4(std::vector<std::string> &rows) { std::span<std::string> it(rows); std::string_view r = rows.front(); for (int x : std::views::iota(0, 3) | std::views::transform([&it](int i) { it[0] = "a string that is not a short one"; return i; })) use(r, x); } // expected-error {{the loop over 'std::views::iota(0, 3) | std::views::...' continues after a step of the loop over 'std::views::iota(0, 3) | std::views::...', whose callable may change 'rows' [weavec-safe:stale-borrow]}} expected-error {{'r' was taken from 'rows' before the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}}
void p5(std::vector<Cells> &rows) { Wrap w{&rows}; const Cells &r = rows.front(); for (int x : std::views::iota(0, 3) | std::views::transform([w](int i) { w.rows->clear(); return i; })) use(r, x); } // expected-error {{'r' was taken from 'rows' before the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}}
void p6(std::vector<std::string> &rows) { std::string_view r = rows.front(); for (int x : std::views::iota(0, 3) | std::views::transform([&s = rows[0]](int i) { s = "a string that is not a short one"; return i; })) use(r, x); } // expected-error {{'r' was taken from 'rows' before the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}}
