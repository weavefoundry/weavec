// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 207: a function of the library that removes or assigns
// elements is given nothing that borrows from them.
#include <algorithm>
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <weavec.h>
using SV = std::string_view;
namespace a {
void a(std::vector<std::string> &v) { std::erase_if(v, [x = SV(v[0])](const std::string &s) { return s == x; }); } // expected-error {{'x' points into 'v', which 'erase_if' changes while it reads 'x' [weavec-safe:call-alias]}}
void b(std::vector<std::string> &v) { const std::string &x = v[0]; std::erase_if(v, [&](const std::string &s) { return s == x; }); } // expected-error {{'x' points into 'v', which 'erase_if' changes while it reads 'x' [weavec-safe:call-alias]}}
void c(std::vector<std::string> &v) { std::erase(v, v[0]); } // expected-error {{'v[0]' points into 'v', which 'erase' changes while it reads 'v[0]' [weavec-safe:call-alias]}}
void d(std::vector<std::string> &v) { v.erase(std::remove(v.begin(), v.end(), v[0]), v.end()); }
void e(std::vector<std::string> &v) { const std::string &x = v[0]; std::ranges::sort(v, [&](auto &p, auto &q) { return p.size() + x.size() < q.size(); }); }
void f(std::vector<std::string> &v) { const std::string &x = v[0]; std::ranges::sort(v, {}, [&](auto &p) { return p.size() < x.size(); }); }
void g(std::vector<std::string> &v) { SV x = v[0]; std::replace_if(v.begin(), v.end(), [&](auto &p) { return p == x; }, "a"); } // expected-error {{'x' points into 'v', which 'replace_if' changes while it reads 'x' [weavec-safe:call-alias]}}
void h(std::vector<std::string> &v) { std::replace(v.begin(), v.end(), v[0], v[1]); }
void i(std::vector<int> &v) { std::fill(v.begin(), v.end(), v[0]); }
void j(std::list<std::string> &v) { v.remove(v.front()); }
void k(std::vector<std::string> &v) { std::string x = v[0]; std::erase_if(v, [&](const std::string &s) { return s == x; }); }
void l(std::vector<std::string> &v) { std::vector<SV> seen; for (auto &s : v) seen.push_back(s); std::erase_if(v, [&](const std::string &s) { return s == seen[0]; }); } // expected-error {{'seen' points into 'v', which 'erase_if' changes while it reads 'seen' [weavec-safe:call-alias]}}
void m(std::map<std::string, int> &v) { const std::string &x = v.begin()->first; std::erase_if(v, [&](const auto &s) { return s.first == x; }); } // expected-error {{'x' points into 'v', which 'erase_if' changes while it reads 'x' [weavec-safe:call-alias]}}
void n(std::map<std::string, int> &v) { const std::string &x = v.begin()->first; v.erase(x); }
void o(std::vector<std::string> &v) { v.push_back(v[0]); }
void p(std::vector<std::string> &v) { v.insert(v.begin(), v[0]); }
void q(std::vector<std::string> &v) { v.insert(v.begin(), v.begin(), v.end()); } // expected-error {{'v.begin()' points into 'v', which 'insert' changes while it reads 'v.begin()' [weavec-safe:call-alias]}}
void r(std::vector<std::string> &v) { v.assign(v.begin() + 1, v.end()); } // expected-error {{'v.begin() + 1' points into 'v', which 'assign' changes while it reads 'v.begin() + 1' [weavec-safe:call-alias]}}
void s(std::string &t) { t.replace(0, 1, SV(t)); }
void ta(std::vector<std::string> &v, std::vector<std::string> &w) { v.insert(v.end(), w.begin(), w.end()); v.assign(w.begin(), w.end()); }
void tb(std::vector<std::string> &v) { v.erase(v.begin(), v.begin() + 1); v.insert(v.begin(), 2, v[0]); }
void tc(std::string &v) { v.insert(v.begin(), v.begin(), v.end()); }
void td(std::vector<std::string> &v, std::vector<std::string> &out) { std::copy(v.begin(), v.end(), std::back_inserter(out)); std::ranges::copy_if(v, std::back_inserter(out), [&](auto &s) { return s != v[0]; }); }
void te(std::vector<int> &v, std::vector<int> &idx) { std::ranges::sort(idx, [&](int a, int b) { return v[a] < v[b]; }); }
void tf(std::list<std::string> &v) { const std::string &x = v.front(); v.remove_if([&](auto &s) { return s == x; }); } // expected-error {{'x' points into 'v', which 'remove_if' changes while it reads 'x' [weavec-safe:call-alias]}}
void tg(std::list<std::string> &v) { v.remove_if([n = v.size()](auto &s) { return s.size() == n; }); }
void th(std::vector<std::string> &v, const std::vector<std::string> &drop) { std::erase_if(v, [&](auto &s) { return std::ranges::find(drop, s) != drop.end(); }); }
void ti(std::vector<std::string> &v, SV prefix) { std::erase_if(v, [&](auto &s) { return s.starts_with(prefix); }); }
void tj(std::vector<std::string> &v) { std::size_t longest = 0; std::erase_if(v, [&](auto &s) { longest = std::max(longest, s.size()); return s.empty(); }); }
}
namespace b {
struct Row { std::string name; int score = 0; };
void a(std::vector<std::unique_ptr<Row>> &v) { const Row *worst = v[0].get(); std::erase_if(v, [&](const auto &p) { return worst == p.get(); }); }
void b(std::vector<std::unique_ptr<Row>> &v) { const Row *worst = v[0].get(); std::erase_if(v, [&](const auto &p) { return p.get() == worst || p->score < worst->score; }); } // expected-error {{'worst' points into 'v', which 'erase_if' changes while it reads 'worst' [weavec-safe:call-alias]}}
void c(std::vector<std::unique_ptr<Row>> &v) { const Row &worst = *v[0]; std::erase_if(v, [&](const auto &p) { return p.get() == &worst; }); }
void d(std::vector<std::unique_ptr<Row>> &v) { const Row &worst = *v[0]; std::erase_if(v, [&](const auto &p) { return p->name == worst.name; }); } // expected-error {{'worst' points into 'v', which 'erase_if' changes while it reads 'worst' [weavec-safe:call-alias]}}
void e(std::vector<std::unique_ptr<Row>> &v) { const Row *worst = v[0].get(); std::erase_if(v, [=](const auto &p) { return p.get() == worst; }); }
int g(std::vector<std::unique_ptr<Row>> &v) { const Row *worst = v[0].get(); std::erase_if(v, [&](const auto &p) { return p.get() == worst; }); return worst->score; } // expected-error {{'worst' was taken from 'v' before the call to 'erase_if', which may change what 'v' owns [weavec-safe:stale-borrow]}}
}
namespace c {
struct Row { std::string name; int score = 0; std::vector<int> marks; };
void a(std::vector<Row> &rows) { std::ranges::sort(rows, std::greater{}, &Row::score); }
void b(std::vector<Row> &rows) { const int best = rows[0].score; std::erase_if(rows, [&](const Row &r) { return r.score < best; }); }
void c(std::vector<Row> &rows, const Row &like) { std::erase_if(rows, [&](const Row &r) { return r.name == like.name; }); }
void d(std::vector<Row> &rows) { for (auto &r : rows) std::erase_if(r.marks, [&](int m) { return m < r.score; }); }
void e(std::vector<Row> &rows) { for (auto &r : rows) std::ranges::transform(r.marks, r.marks.begin(), [&](int m) { return m + r.score; }); }
void f(std::vector<int> &v) { std::ranges::transform(v, v.begin(), [&](int m) { return m + v[0]; }); }
void g(std::vector<int> &v) { std::ranges::for_each(v, [&, x = v[0]](int &m) { m += x; }); }
void h(std::unordered_map<std::string, Row> &m, const std::set<std::string> &keep) { std::erase_if(m, [&](const auto &kv) { return !keep.contains(kv.first); }); }
struct Table { std::vector<Row> rows; std::map<std::string, int> index; int floor = 0;
  void prune() { std::erase_if(rows, [this](const Row &r) { return r.score < floor; }); }
  void drop(SV name) { std::erase_if(rows, [&](const Row &r) { return r.name == name; }); }
  void unindexed() { std::erase_if(rows, [&](const Row &r) { return !index.contains(r.name); }); }
  void dedupe() { std::erase_if(rows, [&](const Row &r) { return rows.size() > 3 && r.score < 0; }); }
  void twice() { drop(rows[0].name); } // expected-error {{'this->rows[0].name' points into 'this object', which 'drop' may change through 'this' [weavec-safe:call-alias]}}
  void sortBy(const std::vector<int> &w) { std::ranges::sort(rows, [&](const Row &a, const Row &b) { return w[(size_t)a.score] < w[(size_t)b.score]; }); }
  void fill() { std::ranges::fill(rows.back().marks, rows.back().score); }
  void fill2() { std::ranges::replace(rows.back().marks, rows.back().marks[0], 3); }
};
void i(std::vector<std::unique_ptr<Row>> &v, const Row *gone) { std::erase_if(v, [&](const auto &p) { return p.get() == gone; }); }
void j(std::vector<std::unique_ptr<Row>> &v) { const Row *worst = v[0].get(); std::erase_if(v, [&](const auto &p) { return p.get() == worst; }); }
void j2(std::vector<std::unique_ptr<Row>> &v) { const Row *worst = v[0].get(); std::erase_if(v, [&](const auto &p) { return p->score == worst->score; }); } // expected-error {{'worst' points into 'v', which 'erase_if' changes while it reads 'worst' [weavec-safe:call-alias]}}
void k(std::vector<Row> &v) { const auto it = std::ranges::max_element(v, {}, &Row::score); std::iter_swap(v.begin(), it); }
void m(std::vector<std::string> &v, const std::string &s) { std::ranges::replace(v, s, std::string()); std::ranges::fill(v, s); }
void n(std::vector<std::string> &v, std::vector<std::string> &w) { std::ranges::set_union(v, w, std::back_inserter(w)); } // expected-error {{'w' is read while 'operator()' adds to the container that it is in [weavec-safe:call-alias]}}
void o(std::vector<Row> &v, std::vector<std::string> &names) { std::ranges::transform(v, std::back_inserter(names), &Row::name); std::ranges::copy(names | std::views::take(2), names.begin()); }
}
