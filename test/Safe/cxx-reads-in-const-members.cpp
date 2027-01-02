// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 227: a const member function of a class whose state is
// behind a pointer reads it through the views of ranges.
#include <algorithm>
#include <expected>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include <weavec.h>
namespace w154 {
struct Item { std::string name; int n = 0; };
class Cat {
  struct Impl { std::map<std::string, Item, std::less<>> items; std::vector<Item> all; std::string s; };
  std::unique_ptr<Impl> impl_;
public:
  bool a1(std::string_view k) const { const auto it = impl_->items.find(k); return it != impl_->items.end(); }
  int a2(std::string_view k) const { const auto it = impl_->items.find(k); return it == impl_->items.end() ? 0 : it->second.n; }
  std::string a3(std::string_view k) const { auto it = impl_->items.find(k); return it == impl_->items.end() ? "" : it->second.name; }
  std::optional<Item> a4(std::string_view k) const { auto it = impl_->items.find(k); if (it == impl_->items.end()) return std::nullopt; return it->second; }
  std::vector<std::string_view> a7() const { std::vector<std::string_view> out; for (const auto &name : impl_->items | std::views::keys) out.push_back(name); return out; }
  std::vector<std::string_view> a8() const { std::vector<std::string_view> out; for (const auto &[name, i] : impl_->items) out.push_back(name); return out; }
  int a9() const { int n = 0; for (const Item &i : impl_->all | std::views::filter([](const Item &i) { return i.n > 1; })) n += i.n; return n; }
  int b1() const { int n = 0; for (Item &i : impl_->all) n += ++i.n; return n; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  int b2() const { int n = 0; for (auto &i : impl_->all | std::views::take(2)) n += ++i.n; return n; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  int b3(std::string_view k) const { auto it = impl_->items.find(k); return it == impl_->items.end() ? 0 : ++it->second.n; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  int b4() const { int n = 0; for (auto &&[k, v] : impl_->items) n += v.n; return n; }
  int b5() const { int n = 0; for (auto [k, v] : impl_->items) n += v.n; return n; }
  int b6() const { int n = 0; for (auto &v : impl_->items | std::views::values) n += v.n; return n; }
  std::size_t b7() const { return impl_->all.size() + impl_->s.size(); }
  std::string b8() const { std::string out; for (char c : impl_->s) out += c; return out + impl_->s; }
  const Item *b9(std::string_view k) const { auto it = impl_->items.find(k); return it == impl_->items.end() ? nullptr : &it->second; }
  const Item &c1() const { return impl_->all.front(); }
  std::vector<Item> c2() const { return {impl_->all.begin(), impl_->all.end()}; }
  std::vector<int> c3() const { std::vector<int> out; std::ranges::transform(impl_->all, std::back_inserter(out), &Item::n); return out; }
  std::vector<int> c4() const { std::vector<int> out; std::transform(impl_->all.begin(), impl_->all.end(), std::back_inserter(out), [](const Item &i) { return i.n; }); return out; }
  bool c5() const { return std::ranges::any_of(impl_->all, [](const Item &i) { return i.n == 1; }); }
  bool c6() const { return std::any_of(impl_->all.begin(), impl_->all.end(), [](const auto &i) { return i.n == 1; }); }
  void c8() const { std::ranges::sort(impl_->all, {}, &Item::n); } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  void c9() const { impl_->s += "x"; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  std::optional<Item> d1(int n) const { auto it = std::ranges::find(impl_->all, n, &Item::n); if (it == impl_->all.end()) return {}; return *it; }
  int d2() const { return std::accumulate(impl_->all.begin(), impl_->all.end(), 0, [](int a, const Item &i) { return a + i.n; }); }
  std::string_view d3() const { return impl_->s; }
  std::map<std::string, Item, std::less<>> d4() const { return impl_->items; }
  bool d5(std::string_view k) const { if (auto it = impl_->items.find(k); it != impl_->items.end() && it->second.n > 2) return true; return false; }
};
} // namespace w154
namespace w166 {
struct Item { std::string name; int n = 0; };
struct Impl { std::map<std::string, Item> items; std::map<int, int> nums; std::map<std::string, int> sn; std::map<int, std::unique_ptr<int>> up; };
struct A { std::unique_ptr<Impl> impl_; std::map<std::string, Item> own;
  int a1() const { int n = 0; for (auto [k, v] : impl_->items) n += v.n; return n; }
  int a2() const { int n = 0; for (auto [k, v] : impl_->nums) n += v; return n; }
  int a3() const { int n = 0; for (auto [k, v] : impl_->sn) n += v; return n; }
  int a4() const { int n = 0; for (auto p : impl_->sn) n += p.second; return n; }
  int a5() const { int n = 0; for (auto [k, v] : own) n += v.n; return n; }
  int a6() const { int n = 0; for (auto [k, v] : impl_->items) { v.name += "x"; n += (int)v.name.size(); } return n; }
  int a7() const { int n = 0; for (auto p : impl_->items) { p.second.name += "x"; n += (int)p.first.size(); } return n; }
  std::vector<Item> a8() const { std::vector<Item> out; for (auto [k, v] : impl_->items) out.push_back(std::move(v)); return out; }
};
struct Bad { int *n; Bad(int *n) : n(n) {} Bad(const Bad &) = default; Bad(Bad &b) : n(b.n) { ++*b.n; } }; // expected-error {{the address of 'n' is kept by 'n', and 'Bad' only borrows it [weavec-safe:escape]}}
struct B { std::map<int, Item> own; std::vector<std::pair<int, std::string>> v; std::vector<std::tuple<int, std::string>> t;
  int a1() const { int n = 0; for (auto [k, s] : v) n += k + (int)s.size(); return n; }
  int a2() const { int n = 0; for (auto [k, s] : t) n += k + (int)s.size(); return n; }
  int a3() { std::string &x = v[0].second; for (auto [k, s] : v) x += s; return 1; }
  int a4() { std::pair<long, std::string> p = v[0]; p.second = "a"; return (int)p.first; }
};
} // namespace w166
