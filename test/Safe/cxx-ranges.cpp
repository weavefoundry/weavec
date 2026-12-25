// An iterator of a view of a range is into the range, so a change of the range
// ends it, while the view reads the range again and stays valid; one that
// keeps where its `begin()` was (`std::views::filter`) does not. A borrow of a
// default argument's temporary ends with the statement (RFC 0053, amendments
// 32, 33 and 36).
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <map>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

void use(const auto &...);
inline constexpr auto big = [](int i) { return i > 1; };

// A view of a vector reads it again; what it found in it does not move along.
void views(std::vector<int> &v) { auto view = v | std::views::take(3); v.push_back(1); for (int x : view) use(x); }
void loops(std::vector<int> &v) { for (int &x : v | std::views::filter(big)) x += 1; v.push_back(1); }
void iterator(std::vector<int> &v) { auto view = v | std::views::take(3); auto it = view.begin(); v.push_back(1); use(*it); } // expected-error {{'it' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void found(std::vector<int> &v) { auto view = std::views::take(v, 2); auto it = std::ranges::find(view, 2); v.push_back(1); use(*it); } // expected-error {{'it' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void front(std::vector<int> &v) { int &x = (v | std::views::take(1)).front(); v.push_back(1); use(x); } // expected-error {{'x' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void grows(std::vector<int> &v) { for (int x : v | std::views::filter(big)) v.push_back(x); } // expected-error {{the loop over 'v | std::views::filter(big)' continues after 'push_back' may have changed 'v' [weavec-safe:stale-borrow]}}
void chained(std::vector<int> &v) { for (int x : v | std::views::filter(big) | std::views::take(4)) v.push_back(x); } // expected-error {{the loop over 'v | std::views::filter(big) | std::vi...' continues after 'push_back' may have changed 'v' [weavec-safe:stale-borrow]}}
auto returned() { std::vector<int> v; return v | std::views::take(1); } // expected-error {{'v | std::views::take(1)' holds a borrow of 'v' and is returned [weavec-safe:escape]}}

// One that keeps the position it found.
void cached(std::vector<int> &v) { auto f = v | std::views::filter(big); for (int x : f) use(x); v.push_back(1); for (int x : f) use(x); } // expected-error {{'f' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}} expected-error {{the loop over 'f' continues after 'push_back' may have changed 'v' [weavec-safe:stale-borrow]}}
void unused(std::vector<int> &v) { auto f = v | std::views::filter(big); v.push_back(1); for (int x : f) use(x); }
void nested(std::vector<int> &v) { auto f = v | std::views::filter(big) | std::views::take(3); use(*f.begin()); v.push_back(1); use(*f.begin()); } // expected-error {{'f' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}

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
