// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 193: a view of what a reference to `const` refers to, left
// where the caller does not expect it.
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>
namespace algorithms {
void a1(std::string_view *a, const std::vector<std::string> &s) { a[0] = s[0]; } // expected-error {{'a[0]' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a2(std::string_view *a, const std::vector<std::string> &s) { std::copy(s.begin(), s.end(), a); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a3(std::string_view *a, const std::vector<std::string> &s) { std::ranges::copy(s, a); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a4(std::vector<std::string_view> &a, const std::vector<std::string> &s) { std::copy(s.begin(), s.end(), std::back_inserter(a)); } // expected-error {{'std::back_inserter(a)' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a5(std::vector<std::string_view> &a, const std::vector<std::string> &s) { std::copy(s.begin(), s.end(), a.begin()); } // expected-error {{'a.begin()' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a6(std::span<std::string_view> a, const std::vector<std::string> &s) { std::copy(s.begin(), s.end(), a.begin()); } // expected-error {{'a.begin()' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a7(std::string_view *a, const std::string *s) { std::copy(s, s + 1, a); } // expected-error {{the address of 's' is kept by 'a', and 'a7' only borrows it [weavec-safe:escape]}}
void a8(std::vector<std::string_view> &a, const std::vector<std::string> &s) { a.assign(s.begin(), s.end()); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a9(std::vector<std::string_view> &a, const std::vector<std::string> &s) { for (const auto &x : s) a.push_back(x); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void b1(std::vector<std::string_view> &a, const std::vector<std::string> &s) { a.insert(a.end(), s.begin(), s.end()); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void b2(std::string_view *a, const std::vector<std::string_view> &s) { std::copy(s.begin(), s.end(), a); }
void b3(std::string *a, const std::vector<std::string> &s) { std::copy(s.begin(), s.end(), a); }
void b4(std::string_view *a, const std::vector<std::string> &s) { a[0] = s.front(); } // expected-error {{'a[0]' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void b5(std::string_view *a, const std::vector<std::string> &s) { std::transform(s.begin(), s.end(), a, [](const std::string &x) { return std::string_view(x); }); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void b6(std::string_view *a, std::vector<std::string> &s) { std::copy(s.begin(), s.end(), a); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void b7(std::string_view *a, std::span<const std::string> s) { std::copy(s.begin(), s.end(), a); }
}
struct V { std::string_view s; int n; };
void a1(V *a, const std::string &s) { a->s = s; } // expected-error {{'a->s' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a2(V &a, const std::string &s) { a = V{s, 1}; } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a3(V &a, const std::string &s) { a = {s, 1}; } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a4(std::vector<V> &a, const std::string &s) { a.push_back({s, 1}); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a5(std::vector<V> &a, const std::string &s) { a.emplace_back(V{s, 1}); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a6(std::vector<V> &a, const std::vector<std::string> &s) { std::transform(s.begin(), s.end(), std::back_inserter(a), [](const std::string &x) { return V{x, 1}; }); } // expected-error {{'std::back_inserter(a)' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a7(std::vector<V> &a, const std::vector<std::string> &s) { std::ranges::transform(s, a.begin(), [](const std::string &x) { return V{x, 1}; }); } // expected-error {{'a.begin()' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a8(std::optional<std::string_view> &a, const std::string &s) { a = s; } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a9(std::optional<std::string_view> &a, const std::string &s) { a.emplace(s); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void b1(std::map<int, std::string_view> &a, const std::string &s) { a[1] = s; } // expected-error {{'a[1]' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void b2(std::map<int, std::string_view> &a, const std::string &s) { a.insert_or_assign(1, s); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void b3(std::map<int, std::string_view> &a, const std::string &s) { a.insert({1, s}); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void b4(std::map<int, std::string_view> &a, const std::string &s) { a.try_emplace(1, s); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void b5(std::variant<int, std::string_view> &a, const std::string &s) { a = std::string_view(s); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void b6(std::variant<int, std::string_view> &a, const std::string &s) { a.emplace<std::string_view>(s); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void b7(std::pair<int, std::string_view> &a, const std::string &s) { a.second = s; } // expected-error {{'a.second' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void b8(std::tuple<int, std::string_view> &a, const std::string &s) { std::get<1>(a) = s; } // expected-error {{'std::get<1>(a)' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void b9(std::tuple<int, std::string_view> &a, const std::string &s) { a = std::tuple(1, std::string_view(s)); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void c1(std::string_view &a, const std::string &s) { std::exchange(a, s); } // expected-error {{the address of 's' is kept by 'a', and 'c1' only borrows it [weavec-safe:escape]}}
void c2(std::string_view &a, const std::string &s) { std::string_view b = s; std::swap(a, b); } // expected-error {{the address of 's' is kept by 'a', and 'c2' only borrows it [weavec-safe:escape]}}
void c3(std::string_view &a, const std::string &s) { [&] { a = s; }(); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void c4(std::string_view &a, const std::string &s) { auto f = [&](std::string_view x) { a = x; }; f(s); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void c5(std::vector<std::string_view> &a, const std::vector<std::string> &s) { std::ranges::for_each(s, [&](const auto &x) { a.push_back(x); }); } // expected-error {{'a' would keep a borrow of the parameter 'x', which is lent for the call only [weavec-safe:escape]}} // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void c6(std::vector<std::string_view> &a, const std::vector<std::string> &s) { a = std::vector<std::string_view>(s.begin(), s.end()); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void c7(std::vector<std::string_view> &a, const std::vector<std::string> &s) { std::vector<std::string_view> b(s.begin(), s.end()); a.swap(b); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void c8(std::vector<std::string_view> &a, const std::vector<std::string> &s) { std::vector<std::string_view> b(s.begin(), s.end()); a = std::move(b); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void c9(std::function<void()> &a, const std::string &s) { a = [&s] {}; } // expected-error {{the lambda is kept by 'a' and captures 's' by reference [weavec-safe:escape]}}
void d1(std::vector<std::function<void()>> &a, const std::string &s) { a.push_back([&s] {}); } // expected-error {{the lambda is kept by 'a' and captures 's' by reference [weavec-safe:escape]}}
void d2(const std::string *&a, const std::string &s) { a = &s; } // expected-error {{the address of 's' is kept by 'a', and 'd2' only borrows it [weavec-safe:escape]}}
void d3(const std::string **a, const std::string &s) { *a = &s; } // expected-error {{the address of 's' is kept by '*a', and 'd3' only borrows it [weavec-safe:escape]}}
void d4(std::vector<const std::string *> &a, const std::vector<std::string> &s) { for (auto &x : s) a.push_back(&x); }
void d5(std::vector<const std::string *> &a, const std::vector<std::string> &s) { std::ranges::transform(s, std::back_inserter(a), [](const std::string &x) { return &x; }); }
void d6(std::span<const std::string> &a, const std::vector<std::string> &s) { a = s; } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void d7(std::vector<std::string>::const_iterator &a, const std::vector<std::string> &s) { a = s.begin(); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void d8(std::vector<std::reference_wrapper<const std::string>> &a, const std::string &s) { a.push_back(s); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void d9(std::vector<std::reference_wrapper<const std::string>> &a, const std::vector<std::string> &s) { a.assign(s.begin(), s.end()); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void e1(std::unique_ptr<V> &a, const std::string &s) { a = std::make_unique<V>(V{s, 1}); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void e2(std::shared_ptr<V> &a, const std::string &s) { a = std::make_shared<V>(s, 1); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
