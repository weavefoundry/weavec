// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 227: a const member function of a class whose state is
// behind a pointer copies what it found, also into a std::expected.
#include <algorithm>
#include <concepts>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
namespace w160 {
struct Item { int n = 0; };
struct Impl { std::map<int, Item> items; std::vector<Item> all; };
struct A { std::unique_ptr<Impl> impl_;
  int a1() const { int n = 0; for (const auto &v : impl_->items | std::views::values) n += v.n; return n; }
  int a2() const { int n = 0; for (const auto &v : impl_->all | std::views::reverse) n += v.n; return n; }
  int a3() const { int n = 0; for (const auto &v : impl_->all | std::views::filter([](const Item &i) { return i.n > 1; })) n += v.n; return n; }
  int a4() const { int n = 0; for (const auto &v : impl_->all | std::views::take(2)) n += v.n; return n; }
  int a5() const { int n = 0; for (int v : impl_->all | std::views::transform([](const Item &i) { return i.n; })) n += v; return n; }
  int a6() const { int n = 0; for (int v : impl_->all | std::views::transform(&Item::n)) n += v; return n; }
  int a7() const { int n = 0; for (int v : impl_->items | std::views::keys) n += v; return n; }
  int a8() const { int n = 0; for (auto &v : impl_->items | std::views::values) n += v.n; return n; }
  int a9() const { int n = 0; for (auto [k, v] : impl_->items) n += v.n; return n; }
  int b1() const { for (auto &v : impl_->items | std::views::values) v.n = 1; return 1; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  int b2() const { for (auto &[k, v] : impl_->items) v.n = 1; return 1; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  int b3() const { int n = 0; for (auto &[k, v] : impl_->items) n += v.n; return n; }
  int b4() const { int n = 0; for (auto [k, v] : impl_->items) { v.n = 2; n += v.n; } return n; }
  int b5() const { auto view = impl_->items | std::views::values; int n = 0; for (const auto &v : view) n += v.n; return n; }
  int b6() const { return std::ranges::max(impl_->items | std::views::values, {}, &Item::n).n; }
  int b7() const { for (auto &v : impl_->all | std::views::filter([](Item &i) { i.n = 1; return true; })) (void)v; return 1; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  std::vector<int> b8() const { auto k = impl_->items | std::views::keys; return std::vector<int>(k.begin(), k.end()); }
};
} // namespace w160
namespace w172 {
struct Item { std::string name; int n = 0; };
class D { struct C { virtual ~C() = default; virtual std::unique_ptr<C> clone() const = 0; }; template <class F> struct M final : C { F f; explicit M(F f) : f(std::move(f)) {} std::unique_ptr<C> clone() const override { return std::make_unique<M>(f); } }; std::unique_ptr<C> self_;
public: template <class F> requires(!std::same_as<std::remove_cvref_t<F>, D>) explicit D(F f) : self_(std::make_unique<M<F>>(std::move(f))) {} D(const D &o) : self_(o.self_->clone()) {} D(D &&) noexcept = default; };
struct Impl { std::map<std::string, Item> items; std::map<int, D> ds; std::map<int, std::function<int()>> fs; };
struct A { std::unique_ptr<Impl> impl_; std::map<std::string, Item> own;
  std::expected<Item, int> a1(const std::string &k) const { const auto it = impl_->items.find(k); return it == impl_->items.end() ? std::expected<Item, int>(std::unexpected(1)) : std::expected<Item, int>(it->second); }
  std::optional<Item> a2(const std::string &k) const { const auto it = impl_->items.find(k); if (it == impl_->items.end()) return std::nullopt; return it->second; }
  std::expected<D, int> a3(int k) const { const auto it = impl_->ds.find(k); if (it == impl_->ds.end()) return std::unexpected(1); return it->second; }
  std::optional<D> a4(int k) const { const auto it = impl_->ds.find(k); if (it == impl_->ds.end()) return std::nullopt; return std::optional<D>(it->second); }
  std::optional<std::function<int()>> a5(int k) const { const auto it = impl_->fs.find(k); if (it == impl_->fs.end()) return std::nullopt; return it->second; }
  std::pair<Item, int> a6(const std::string &k) const { const auto it = impl_->items.find(k); if (it == impl_->items.end()) return {}; return {it->second, 1}; }
  std::vector<Item> a7() const { std::vector<Item> v; for (auto it = impl_->items.begin(); it != impl_->items.end(); ++it) v.push_back(it->second); return v; }
  std::vector<int> a8() const { auto k = impl_->items | std::views::values; std::vector<int> v; for (auto &x : k) v.push_back(x.n); return v; }
  std::vector<Item> a9() const { auto k = impl_->items | std::views::values; return std::vector<Item>(k.begin(), k.end()); }
  std::vector<Item> b1() const { std::vector<Item> out(impl_->items.size()); std::ranges::copy(impl_->items | std::views::values, out.begin()); return out; }
  std::string b2() const { std::string s; for (auto &[k, v] : impl_->items) s += k + v.name; return s; }
};
struct B { std::unique_ptr<Impl> impl_;
  int a1() const { auto k = impl_->items | std::views::values; auto it = k.begin(); auto &x = *it; x.n = 1; return 1; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  int a2() const { auto k = impl_->items | std::views::values; (*k.begin()).n = 1; return 1; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  int a3() const { auto k = impl_->items | std::views::values; std::ranges::for_each(k, [](Item &i) { i.n = 1; }); return 1; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  int a4() const { auto k = impl_->items | std::views::values; std::for_each(k.begin(), k.end(), [](Item &i) { i.n = 1; }); return 1; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  int a5() const { auto k = impl_->items | std::views::values; std::for_each(k.begin(), k.end(), [](const Item &i) { (void)i; }); return 1; }
  std::vector<Item *> a6() const { std::vector<Item *> v; for (auto &x : impl_->items | std::views::values) v.push_back(&x); return v; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  std::vector<std::string_view> a7() const { std::vector<std::string_view> v; for (auto &x : impl_->items | std::views::keys) v.push_back(x); return v; }
  auto a8() const { return impl_->items | std::views::values; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
};
} // namespace w172
namespace w187 {
struct Fn { int n = 0; int operator()(int x) const { return x + n; } };
struct Counted { mutable int copies = 0; int k = 0; Counted() = default; Counted(Counted &o) : k(++o.k) {} Counted(const Counted &o) : k(o.k) {} Counted(Counted &&) = default; int operator()(int x) const { return x + k; } };
struct Impl { std::map<int, Fn> fns; std::map<int, Counted> cs; std::map<int, std::function<int(int)>> fs; };
struct A { std::unique_ptr<Impl> impl_;
  std::optional<Fn> a1(int k) const { auto it = impl_->fns.find(k); return it == impl_->fns.end() ? std::optional<Fn>() : std::optional<Fn>(it->second); }
  std::expected<Fn, int> a2(int k) const { auto it = impl_->fns.find(k); if (it == impl_->fns.end()) return std::unexpected(1); return std::expected<Fn, int>(it->second); }
  std::function<int(int)> a3(int k) const { auto it = impl_->fns.find(k); if (it == impl_->fns.end()) return nullptr; return it->second; }
  std::optional<Counted> a4(int k) const { auto it = impl_->cs.find(k); if (it == impl_->cs.end()) return std::nullopt; return std::optional<Counted>(it->second); } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  Fn *a5(int k) const { auto it = impl_->fns.find(k); return it == impl_->fns.end() ? nullptr : &it->second; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  std::function<int(int)> a6(int k) const { auto it = impl_->fs.find(k); return it == impl_->fs.end() ? std::function<int(int)>() : it->second; }
};
} // namespace w187
