// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0053, amendment 101: what a step of a view of a range may change is read
// from the callables it holds, by their types and, for a lambda, its body: two
// loops over views that only read may be nested. A lambda that changes what it
// captured does so wherever the view was made.

#include <functional>
#include <map>
#include <ranges>
#include <string>
#include <vector>
#include <utility>
#include <iostream>
using Cells = std::vector<int>;
void use(const auto &...);
class Row {
public:
  explicit Row(const Cells &cells) : cells_(cells) {}
  auto values() const { return std::views::iota(0, 3) | std::views::transform([*this](int i) { return cells_.at(i); }); }
private:
  const Cells &cells_;
};
class Changing {
public:
  explicit Changing(std::vector<Cells> &rows) : rows_(rows) {}
  auto values() const { return std::views::iota(0, 3) | std::views::transform([*this](int i) { rows_.clear(); return i; }); }
  auto lambda() const { return [*this](int i) { rows_.clear(); return i; }; }
private:
  std::vector<Cells> &rows_;
};
class Extract {
public:
  int run(const std::vector<Cells> &rows) const {
    int sum = 0;
    for (const Row row : rows | std::views::transform([](const Cells &cells) { return Row(cells); }) | std::views::filter(std::cref(keep_)))
      for (const int value : row.values())
        sum += value;
    return sum;
  }
private:
  std::function<bool(const Row &)> keep_;
};
void changes(std::vector<Cells> &rows) {
  const Changing all(rows);
  for (const Cells &row : rows) for (int value : all.values()) use(row, value); // expected-error {{the loop over 'rows' continues after a step of the loop over 'all.values()', whose callable may change 'rows' [weavec-safe:stale-borrow]}} expected-error {{'row' was taken from 'rows' before a step of the loop over 'all.values()', whose callable may change 'rows' [weavec-safe:stale-borrow]}}
}
// A lambda of the function that reads what it captured, and one that does not.
void reads(std::vector<Cells> &rows, int least) {
  for (const Cells &row : rows) for (int v : row | std::views::filter([&](int i) { return i > least && !rows.empty(); })) use(row, v);
}
void clears(std::vector<Cells> &rows) {
  for (const Cells &row : rows) for (int v : std::views::iota(0, 3) | std::views::filter([&](int i) { rows.clear(); return i > 0; })) use(row, v); // expected-error {{the loop over 'rows' continues after the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}} expected-error {{'row' was taken from 'rows' before the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}}
}
void helper(std::vector<Cells> &rows);
void clearsBelow(std::vector<Cells> &rows) {
  for (const Cells &row : rows) for (int v : std::views::iota(0, 3) | std::views::filter([&](int i) { helper(rows); return i > 0; })) use(row, v); // expected-error {{the loop over 'rows' continues after the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}} expected-error {{'row' was taken from 'rows' before the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}}
}
void lent(std::vector<Cells> &rows) {
  const auto drop = [&] { rows.clear(); };
  for (const Cells &row : rows) for (int v : std::views::iota(0, 3) | std::views::filter([&](int i) { drop(); return i > 0; })) use(row, v); // expected-error {{the loop over 'rows' continues after the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}} expected-error {{'row' was taken from 'rows' before the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}}
}
void hidden(std::vector<Cells> &rows) {
  const std::function<void()> drop = [&] { rows.clear(); };
  for (const Cells &row : rows) for (int v : std::views::iota(0, 3) | std::views::filter([&](int i) { drop(); return i > 0; })) use(row, v); // expected-error {{the loop over 'rows' continues after the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}} expected-error {{'row' was taken from 'rows' before the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}}
}
void through(std::vector<Cells> &rows) {
  const std::function<bool(int)> drop = [&](int i) { rows.clear(); return i > 0; };
  for (const Cells &row : rows) for (int v : std::views::iota(0, 3) | std::views::filter(std::cref(drop))) use(row, v); // expected-error {{the loop over 'rows' continues after the call to 'cref', which may call 'drop', which changes 'rows' [weavec-safe:stale-borrow]}} expected-error {{'row' was taken from 'rows' before the call to 'cref', which may call 'drop', which changes 'rows' [weavec-safe:stale-borrow]}}
}
// What the callable is given is the outer loop's.
void given(std::vector<Cells> &rows) {
  for (const Cells &row : rows) for (int &v : rows | std::views::transform([](Cells &c) -> int & { c.push_back(1); return c.front(); })) { use(row, v); }
}
void element(std::vector<Cells> &rows) {
  for (Cells &row : rows) for (int each : row) for (int &v : rows | std::views::transform([](Cells &c) -> int & { c.push_back(1); return c.front(); })) { use(each, v); } // expected-error {{the loop over 'row' continues after the call to 'operator|', which may change what 'rows' owns [weavec-safe:stale-borrow]}}
}
void constGiven(std::vector<Cells> &rows) {
  for (Cells &row : rows) for (int each : row) for (int v : rows | std::views::transform([](const Cells &c) { return c.front(); })) { use(each, v); }
}
void generic(std::vector<Cells> &rows) {
  for (Cells &row : rows) for (int each : row) for (int &v : rows | std::views::transform([](auto &c) -> int & { c.push_back(1); return c.front(); })) { use(each, v); } // expected-error {{the loop over 'row' continues after the call to 'operator|', which may change what 'rows' owns [weavec-safe:stale-borrow]}}
}
void genericReads(std::vector<Cells> &rows) {
  for (Cells &row : rows) for (int each : row) for (int v : rows | std::views::transform([](const auto &c) { return c.front(); })) { use(each, v); }
}
struct Clearing { std::vector<Cells> *rows; bool operator()(int i) const { rows->clear(); return i > 0; } };
struct Reading { const std::vector<Cells> *rows; bool operator()(int i) const { return !rows->empty() && i > 0; } };
void functor(std::vector<Cells> &rows) { for (const Cells &row : rows) for (int v : std::views::iota(0, 3) | std::views::filter(Clearing{&rows})) use(row, v); } // expected-error {{the loop over 'rows' continues after the call of 'Clearing{&rows}', which may change what 'Clearing{&rows}' holds, 'rows' [weavec-safe:stale-borrow]}} expected-error {{'row' was taken from 'rows' before the call of 'Clearing{&rows}', which may change what 'Clearing{&rows}' holds, 'rows' [weavec-safe:stale-borrow]}}
void functorReads(std::vector<Cells> &rows) { for (const Cells &row : rows) for (int v : std::views::iota(0, 3) | std::views::filter(Reading{&rows})) use(row, v); }
// A global.
thread_local std::vector<Cells> table;
void global() { for (const Cells &row : std::as_const(table)) for (int v : std::views::iota(0, 3) | std::views::transform([](int i) { table.clear(); return i; })) use(row, v); } // expected-error {{the loop over 'std::as_const(table)' continues after the call to 'operator()', which may change what the global 'table' owns [weavec-safe:stale-borrow]}} expected-error {{'row' points into the global 'table', which the call to 'operator()' may change [weavec-safe:stale-borrow]}}
// What a const object may change.
struct Cached { mutable std::vector<int> seen; int at(int i) const; };
void caches(const Cached &c) { for (int each : c.seen) for (int v : std::views::iota(0, 3) | std::views::transform([&c](int i) { return c.at(i); })) use(each, v); } // expected-error {{the loop over 'c.seen' continues after the call of the lambda, which changes 'c' [weavec-safe:stale-borrow]}}
struct S { std::vector<Cells> rows; std::ostream &out; void show(); void drop(); void part(); int size() const { return 1; } };
void S::show() { for (const Cells &row : rows) for (int v : row | std::views::filter([this](int i) { return i < size(); })) out << v; }
void S::drop() { for (const Cells &row : rows) for (int v : row | std::views::filter([this](int i) { rows.clear(); return i > 0; })) out << v; } // expected-error {{the loop over 'this->rows' continues after the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}} expected-error {{'std::views::filter([this](int i) { th...' may change 'rows', which is passed with it [weavec-safe:call-alias]}}
void S::part() { for (const Cells &row : rows) for (int v : row | std::views::filter([this](int i) { drop(); return i > 0; })) out << v; } // expected-error {{the loop over 'this->rows' continues after the call of the lambda, which changes 'this object' [weavec-safe:stale-borrow]}} expected-error {{'std::views::filter([this](int i) { th...' may change 'this object', which is passed with it [weavec-safe:call-alias]}}
// A mutable lambda that changes its own copy.
void own(std::vector<int> v) {
  auto view = std::views::iota(0, 3) | std::views::transform([v](int) mutable -> int & { v.push_back(1); return v.front(); });
  int &x = *view.begin(); use(*view.begin()); use(x); // expected-error {{'x' was taken from 'view' before the call to 'operator*', which may call 'view.begin()', which may change what 'view.begin()' holds, 'view' [weavec-safe:stale-borrow]}}
}
// Names of references in a const view.
void named(std::vector<std::string> &names) {
  const std::string &first = names.front();
  for (const std::string &n : names | std::views::filter([](const std::string &s) { return !s.empty(); })) use(n); use(first);
}
// A step of a view runs what it was made from.
void piped(std::vector<Cells> &rows) { const Cells &row = rows.front(); auto view = std::views::iota(0, 3) | std::views::filter([&rows](int) { rows.clear(); return true; }); auto it = view.begin(); use(row, *it); } // expected-error {{'row' was taken from 'rows' before the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}}
void counted(std::vector<Cells> &rows) { const Cells &row = rows.front(); use(std::ranges::distance(std::views::iota(0, 3) | std::views::filter([&rows](int) { rows.clear(); return true; }))); use(row); } // expected-error {{'row' was taken from 'rows' before the call of the lambda, which changes 'rows' [weavec-safe:stale-borrow]}}

void steps(std::vector<Cells> &rows) {
  auto all = Changing(rows).values();
  for (const Cells &row : rows) for (int value : all) use(row, value); // expected-error {{the loop over 'rows' continues after a step of the loop over 'all', whose callable may change 'rows' [weavec-safe:stale-borrow]}} expected-error {{'row' was taken from 'rows' before a step of the loop over 'all', whose callable may change 'rows' [weavec-safe:stale-borrow]}}
}
void a(std::vector<Cells> &rows) { Cells &c = rows.front(); auto all = Changing(rows).values(); use(c);  for (int value : all) use(c, value); } // expected-error {{'c' was taken from 'rows' before a step of the loop over 'all', whose callable may change 'rows' [weavec-safe:stale-borrow]}}
void b(std::vector<Cells> &rows) { Changing ch(rows); auto all = ch.values(); Cells &c = rows.front(); for (int value : all) use(c, value); } // expected-error {{'c' was taken from 'rows' before a step of the loop over 'all', whose callable may change 'rows' [weavec-safe:stale-borrow]}}
void d(std::vector<Cells> &rows) { Changing ch(rows); auto all = ch.values(); Cells &c = rows.front(); use(*all.begin()); use(c); } // expected-error {{'c' was taken from 'rows' before the call to 'operator*', which may call 'all.begin()', which may change what 'all.begin()' holds, 'rows' [weavec-safe:stale-borrow]}}
void e(std::vector<Cells> &rows) { Changing ch(rows); auto all = ch.lambda(); Cells &c = rows.front(); use(all(1)); use(c); } // expected-error {{'c' was taken from 'rows' before the call of 'all', which may change what 'all' holds, 'rows' [weavec-safe:stale-borrow]}}
void f(std::vector<Cells> &rows) { auto all = Changing(rows).lambda(); Cells &c = rows.front(); use(all(1)); use(c); } // expected-error {{'c' was taken from 'rows' before the call of 'all', which may change what 'all' holds, 'rows' [weavec-safe:stale-borrow]}}
void g(std::vector<Cells> &rows) { Changing ch(rows); auto all = ch.values(); for (const Cells &c : rows) for (int value : all) use(c, value); } // expected-error {{the loop over 'rows' continues after a step of the loop over 'all', whose callable may change 'rows' [weavec-safe:stale-borrow]}} expected-error {{'c' was taken from 'rows' before a step of the loop over 'all', whose callable may change 'rows' [weavec-safe:stale-borrow]}}
void h(std::vector<Cells> &rows) { Changing ch(rows); auto all = ch.values(); for (const Cells &c : rows) use(c, *all.begin()); } // expected-error {{the loop over 'rows' continues after the call to 'operator*', which may call 'all.begin()', which may change what 'all.begin()' holds, 'rows' [weavec-safe:stale-borrow]}} expected-error {{'c' points into 'rows', which 'operator*' may change before it is used [weavec-safe:stale-borrow]}}
void i(std::vector<Cells> &rows) { Changing ch(rows); auto all = ch.values(); Cells &c = rows.front(); for (int j = 0; j < 2; ++j) for (int value : all) use(c, value); } // expected-error {{'c' was taken from 'rows' before a step of the loop over 'all', whose callable may change 'rows' [weavec-safe:stale-borrow]}}
