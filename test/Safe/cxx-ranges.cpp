// An iterator of a view of a range is into the range, so a change of the range
// ends it, while the view reads the range again and stays valid; one that
// keeps where its `begin()` was (`std::views::filter`) does not. A borrow of a
// default argument's temporary ends with the statement (RFC 0053, amendments
// 32, 33 and 36).
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <list>
#include <map>
#include <memory>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

void use(const auto &...);
inline constexpr auto big = [](int i) { return i > 1; };

// A view of a vector reads it again; what it found in it does not move along.
void views(std::vector<int> &v) { auto view = v | std::views::take(3); v.push_back(1); for (int x : view) use(x); }
void loops(std::vector<int> &v) { for (int &x : v | std::views::filter(big)) x += 1; v.push_back(1); }
void iterator(std::vector<int> &v) { auto view = v | std::views::take(3); auto it = view.begin(); v.push_back(1); use(*it); } // expected-error {{'it' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void found(std::vector<int> &v) { auto view = std::views::take(v, 2); auto it = std::ranges::find(view, 2); if (it == view.end()) return; v.push_back(1); use(*it); } // expected-error {{'it' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void front(std::vector<int> &v) { int &x = (v | std::views::take(1)).front(); v.push_back(1); use(x); } // expected-error {{'x' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void grows(std::vector<int> &v) { for (int x : v | std::views::filter(big)) v.push_back(x); } // expected-error {{the loop over 'v | std::views::filter(big)' continues after 'push_back' may have changed 'v' [weavec-safe:stale-borrow]}}
void chained(std::vector<int> &v) { for (int x : v | std::views::filter(big) | std::views::take(4)) v.push_back(x); } // expected-error {{the loop over 'v | std::views::filter(big) | std::vi...' continues after 'push_back' may have changed 'v' [weavec-safe:stale-borrow]}}
auto returned() { std::vector<int> v; return v | std::views::take(1); } // expected-error {{'v | std::views::take(1)' holds a borrow of 'v' and is returned [weavec-safe:escape]}}

// One that keeps the position it found.
void cached(std::vector<int> &v) { auto f = v | std::views::filter(big); for (int x : f) use(x); v.push_back(1); for (int x : f) use(x); } // expected-error {{'f' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void unused(std::vector<int> &v) { auto f = v | std::views::filter(big); v.push_back(1); for (int x : f) use(x); }
void nested(std::vector<int> &v) { auto f = v | std::views::filter(big) | std::views::take(3); use(*f.begin()); v.push_back(1); use(*f.begin()); } // expected-error {{'f' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
// (It has found nothing before its `begin()`, in a list either.)
void unusedList(std::list<int> &v) { auto f = v | std::views::filter(big); v.clear(); for (int x : f) use(x); }
void usedList(std::list<int> &v) { auto f = v | std::views::filter(big); use(*f.begin()); v.clear(); for (int x : f) use(x); } // expected-error {{'f' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}

// An adaptor is copied into the view it makes, with what it captured; so are
// another view, a predicate and a number.
void piped(std::vector<int> &v) { int n = 3; auto t = std::views::take(n); auto f = v | std::views::filter(big); auto g = f | t; n = 4; t = std::views::take(1); use(*g.begin()); }
auto counted() { return std::views::iota(1, 5) | std::views::filter(big); }
auto moved(std::vector<int> v) { return std::move(v) | std::views::filter(big); }
auto capturing(std::vector<int> &v) { int n = 3; return v | std::views::filter([&](int i) { return i < n; }); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
auto captured(std::vector<int> &v) { int n = 3; auto c = std::views::filter([&](int i) { return i < n; }); return v | c; } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
auto viewing(std::string s) { std::string_view w = s; auto c = std::views::filter([w](char c) { return w.find(c) != w.npos; }); return std::views::iota('a', 'z') | c; } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}

// A stream that a part of the range is written to changes nothing of it.
void pieces(std::ostringstream &out, const std::string &s) { for (const auto part : s | std::views::split(',')) out << std::string_view(part) << ';'; }

// What a view made from a lambda reaches.
class Scores {
  std::vector<int> scores_;
  int least_ = 0;
public:
  int passed() { int n = 0; for (int s : scores_ | std::views::filter([this](int i) { return i > least_; })) n += s; return n; }
  void drops() { for (int s : scores_ | std::views::filter([this](int i) { scores_.pop_back(); return i > least_; })) use(s); } // expected-error {{'std::views::filter([this](int i) { th...' may change 'scores_', which is passed with it [weavec-safe:call-alias]}}
};

// Default arguments.
const std::string &pick(const std::map<int, std::string> &m, const std::string &otherwise = "none") { return m.empty() ? otherwise : m.begin()->second; }
void dangles(const std::map<int, std::string> &m) { const std::string &r = pick(m); use(r); } // expected-error {{'r' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
void statement(const std::map<int, std::string> &m) { use(pick(m)); }
void named(const std::map<int, std::string> &m) { const std::string none = "none"; const std::string &r = pick(m, none); use(r); }

// A view of the elements of each element is into the elements.
using Rows = std::vector<std::vector<int>>;
bool full(const std::vector<int> &row) { return !row.empty(); }
void joinedLoop(Rows v) { for (int x : v | std::views::join) v[0].push_back(x); } // expected-error {{the loop over 'v | std::views::join' continues after 'push_back' may have changed 'v' [weavec-safe:stale-borrow]}}
void joinedOuter(Rows v) { for (int x : v | std::views::join) v.push_back({x}); } // expected-error {{the loop over 'v | std::views::join' continues after 'push_back' may have changed 'v' [weavec-safe:stale-borrow]}}
void joinedIterator(Rows v) { auto j = v | std::views::join; auto it = j.begin(); v[0].push_back(1); use(*it); } // expected-error {{'it' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void joinedFront(Rows v) { auto j = v | std::views::join; int &x = j.front(); v[0].clear(); use(x); } // expected-error {{'x' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void joinedFiltered(Rows v) { for (int x : v | std::views::filter(full) | std::views::join | std::views::take(3)) v[0].push_back(x); } // expected-error {{the loop over 'v | std::views::filter(full) | std::v...' continues after 'push_back' may have changed 'v' [weavec-safe:stale-borrow]}}
void joinedValues(std::map<int, std::vector<int>> m) { for (int x : m | std::views::values | std::views::join) m[1].push_back(x); } // expected-error {{the loop over 'm | std::views::values | std::views::...' continues after 'push_back' may have changed 'm' [weavec-safe:stale-borrow]}}
void joinedWritten(Rows v) { for (int &x : v | std::views::join) x += 1; use(v); }
void joinedLater(Rows v) { auto j = v | std::views::join; v[0].push_back(1); for (int x : j) use(x); }

// An element of a view of a range is in the range: a change of it leaves the
// loop and the element, and ends what points into it.
void elements(Rows v) { for (auto &e : v | std::views::filter(full)) e.push_back(1); for (auto &e : v | std::views::take(2)) e.push_back(1); }
void elementOf(Rows v) { auto w = v | std::views::filter(full); auto &e = *w.begin(); e.push_back(1); use(e); }
void elementGrown(Rows v) { auto w = v | std::views::filter(full); auto &e = *w.begin(); int &x = v[0][0]; e.push_back(1); use(x); } // expected-error {{'x' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void elementOfElement(Rows v) { for (auto &e : v | std::views::filter(full)) { int &x = e[0]; e.push_back(1); use(x); } } // expected-error {{'x' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void outerGrown(Rows v) { for (auto &e : v | std::views::filter(full)) v.push_back(e); } // expected-error {{the loop over 'v | std::views::filter(full)' continues after 'push_back' may have changed 'v' [weavec-safe:stale-borrow]}}
void subrange(Rows v) { const auto s = std::ranges::subrange(v.begin(), v.end()); v.clear(); for (auto &e : s) use(e); } // expected-error {{'s' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void bound() { const auto &[a, b] = *std::make_unique<std::pair<std::string, int>>(); use(a, b); } // expected-error {{'[a, b]' points into a temporary 'std::unique_ptr<std::pair<std::string, int>>', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
