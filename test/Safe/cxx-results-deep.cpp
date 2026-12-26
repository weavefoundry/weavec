// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// What a function returns may point deeper into its argument than one step: a
// 'std::span' of a vector that a map holds, the name of a row of a table, an
// element that a callable of 'std::views::transform' chose. A change of
// whatever can own it, on the way there, ends it; a change of what cannot (the
// name of a row, for a reference to a row) does not. 'std::as_bytes' is a view
// of the bytes of what it is given (RFC 0053, amendment 98).

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
using M = std::map<int, std::vector<int>>;
const int &pick(const M &m, int k);
int *slot(M &m);
std::span<const int> row(const M &m, int k);
int b1(M &m) { const int &r = pick(m, 1); m[1].push_back(3); return r; } // expected-error {{'r' points into 'm', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b2(M &m) { int *p = slot(m); m.at(1) = {}; return *p; } // expected-error {{'p' points into 'm', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
int b3(M &m) { auto s = row(m, 1); m.find(1)->second.clear(); return s[0]; } // expected-error {{'s' points into 'm', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int b4(M &m) { auto s = row(m, 1); for (auto &[k, v] : m) v.push_back(k); return s[0]; } // expected-error {{'s' points into 'm', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b5(M &m) { auto s = row(m, 1); std::vector<int> &v = m[1]; v.push_back(1); return s[0]; } // expected-error {{'s' points into 'm', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
struct Row { std::string name; std::vector<int> cells; std::string_view first() const; };
struct Table { std::vector<Row> rows; std::map<std::string, int> index; int n = 0; };
Row &find(Table &t, int i);
std::string_view nameOf(const Table &t, int i);
int c1(Table &t) { Row &r = find(t, 1); t.rows[0].name = "x"; return r.cells[0]; }
int c2(Table &t) { Row &r = find(t, 1); t.rows[0].cells.push_back(1); return r.cells[0]; }
int c3(Table &t) { Row &r = find(t, 1); t.index["a"] = 1; return r.cells[0]; }
int c4(Table &t) { Row &r = find(t, 1); t.rows.clear(); return r.cells[0]; } // expected-error {{'r' points into 't.rows', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int c5(Table &t) { auto n = nameOf(t, 1); t.rows[0].name += "x"; return n[0]; } // expected-error {{'n' points into 't.rows', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
int c6(Table &t) { auto n = nameOf(t, 1); t.rows[0].cells.push_back(1); t.n = 2; return n[0]; }
int c7(Table &t) { auto n = nameOf(t, 1); t.rows[1] = Row{}; return n[0]; } // expected-error {{'n' points into 't.rows', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
int c8(Table &t) { auto n = nameOf(t, 1); find(t, 2).name = "abc"; return n[0]; } // expected-error {{'n' was taken from 't' before the call to 'find', which may change what 't' owns [weavec-safe:stale-borrow]}}
void rename(Row &r);
int c9(Table &t) { auto n = nameOf(t, 1); rename(t.rows[1]); return n[0]; } // expected-error {{'n' was taken from 't.rows' before the call to 'rename', which may change what 't.rows' owns [weavec-safe:stale-borrow]}}
int c10(Table &t) { auto n = nameOf(t, 1); rename(find(t, 1)); return n[0]; } // expected-error {{'n' was taken from 't' before the call to 'find', which may change what 't' owns [weavec-safe:stale-borrow]}}
int c11(Table &t) { Row &r = find(t, 1); rename(r); return r.cells[0]; }
int c12(Table &t) { Row &r = find(t, 1); auto n = r.first(); rename(r); return n[0]; } // expected-error {{'n' was taken from 't' before the call to 'rename', which may change what 't' owns [weavec-safe:stale-borrow]}}
int c13(Table &t) { Row &r = find(t, 1); auto n = nameOf(t, 1); r.name = "u"; return n[0]; } // expected-error {{'n' points into 't', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
struct Viewer { std::span<const int> s; explicit Viewer(const M &m); int at() const { return s[0]; } };
int d1(M &m) { Viewer v(m); m[1].push_back(1); return v.at(); } // expected-error {{'v' points into 'm', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int d2(M &m) { auto v = std::make_unique<Viewer>(m); m[1].push_back(1); return v->at(); } // expected-error {{'v' points into 'm', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int d3(M &m) { std::optional<Viewer> v; v.emplace(m); m[1].push_back(1); return v->at(); } // expected-error {{'v' points into 'm', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int d4(M &m) { std::vector<Viewer> v; v.emplace_back(m); m[1].push_back(1); return v[0].at(); } // expected-error {{'v' points into 'm', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
struct Doc { std::vector<Row> rows; std::string_view title() const; Row &row(int i); std::span<int> cells(int i); };
int e1(Doc &d) { auto t = d.title(); d.rows[0].name = "z"; return t[0]; } // expected-error {{'t' points into 'd.rows', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
int e2(Doc &d) { auto t = d.cells(1); d.row(0).cells.push_back(1); return t[0]; } // expected-error {{'t' points into 'd', which 'row' may have changed [weavec-safe:stale-borrow]}}
struct In { std::vector<Row> rows_; std::string_view title() const { return rows_[0].name; } Row &row(int i) { return rows_[i]; }
  int f1() { auto t = title(); row(0).name = "x"; return t[0]; } // expected-error {{'t' points into 'rows_', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
};
int f3(In &d) { auto t = d.title(); d.rows_[0].name = "z"; return t[0]; } // expected-error {{'t' points into 'd.rows_', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
using V = std::variant<std::string, std::vector<int>>;
int g2(std::vector<Row> &v) { auto names = v | std::views::transform([](Row &r) -> std::string & { return r.name; }); std::string &s = *names.begin(); char &c = s[0]; v[0].name += "a"; return c; } // expected-error {{'c' points into 'v', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
int g3(std::vector<Row> &v) { auto cs = v | std::views::transform([](Row &r) -> int & { return r.cells[0]; }); int &c = *cs.begin(); v[0].cells.clear(); return c; } // expected-error {{'c' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int g4(std::vector<Row> &v) { for (int &c : v | std::views::transform([](Row &r) -> int & { return r.cells[0]; })) { v[0].cells.clear(); c = 1; } return 0; } // expected-error {{'c' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int g5(std::vector<std::unique_ptr<Row>> &v) { for (Row &r : v | std::views::transform([](auto &p) -> Row & { return *p; })) { r.cells.push_back(1); r.name = ""; } return 0; }
int g6(std::vector<std::unique_ptr<Row>> &v) { for (Row &r : v | std::views::transform([](auto &p) -> Row & { return *p; })) { v[0].reset(); r.name = ""; } return 0; } // expected-error {{'r' points into 'v', which 'reset' may have changed [weavec-safe:stale-borrow]}}
int h2(std::vector<int> &m) { auto b = std::as_bytes(std::span(m)); m.push_back(1); return int(b[0]); } // expected-error {{'b' points into 'm', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int h3(M &m) { std::optional<Viewer> v(m); m[1].push_back(1); return v->at(); } // expected-error {{'v' points into 'm', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int h4(M &m) { std::optional<Viewer> v(std::in_place, m); m[1].push_back(1); return v->at(); } // expected-error {{'v' points into 'm', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int h5(M &m) { std::vector<Viewer> v; v.push_back(Viewer(m)); m[1].push_back(1); return v[0].at(); } // expected-error {{'v' points into 'm', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int h6(M &m, int k) { return pick(m, k) + row(m, 2)[0]; }
int h7(std::vector<int> &v) { std::vector<const int *> p; p.push_back(&v[0]); v[1] = 2; return *p[0]; }
std::span<const std::byte> raw2(const M &m) { return std::as_bytes(std::span(m.at(1))); } // expected-error {{what is returned holds a borrow of 'm', which its type 'std::span<const std::byte>' does not show [weavec-safe:escape]}}
int h8() { std::span<const std::byte> b; { std::vector<int> v{1}; b = std::as_bytes(std::span(v)); } return int(b[0]); } // expected-error {{'b' points into 'v', whose lifetime has ended [weavec-safe:stale-borrow]}}
