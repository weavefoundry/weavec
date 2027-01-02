// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// REQUIRES: cxx-format
// Borrows through what C++23 has: explicit object parameters, several indexes,
// 'auto(x)', the functions of std::expected and std::optional that take a
// function, and the newer views of ranges. (RFC 0053, amendments 260 and 261.)
#include <algorithm>
#include <expected>
#include <map>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
struct S {
  std::string n;
  std::vector<std::string> v;
  template <class Self> auto &&name(this Self &&self) {
    return std::forward<Self>(self).n;
  }
  template <class Self> auto &items(this Self &&self) { return self.v; }
  void add(this S &self, std::string s) { self.v.push_back(std::move(s)); }
  std::string_view first(this const S &self) { return self.v[0]; }
  std::string taken(this S self) { return std::move(self.n); }
  // expected-error@+1 {{what is returned points into 'self.v', which does not outlive the function [weavec-safe:escape]}}
  std::string_view gone(this S self) { return self.v[0]; }
  const std::string &operator[](std::size_t i, std::size_t j) const {
    return v[i + j];
  }
};
S make();
int a1(S &s) {
  auto &x = s.name();
  s.add("a");
  return static_cast<int>(x.size());
}
int b1(S &s) {
  auto &x = s.items()[0];
  s.add("a");
  // expected-error@+1 {{'x' was taken from 's' before the call to 'add', which may change what 's' owns [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.size());
}
int b2(S &s) {
  std::string_view x = s.first();
  s.add("a");
  // expected-error@+1 {{'x' was taken from 's' before the call to 'add', which may change what 's' owns [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.size());
}
int b3() {
  std::string_view x = make().first();
  // expected-error@+1 {{'x' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.size());
}
int b4() {
  auto &&x = make().name();
  // expected-error@+1 {{'x' points into a temporary 'S', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.size());
}
int a2() {
  auto x = make().name();
  return static_cast<int>(x.size());
}
int a3(S &s) {
  std::string x = s.taken();
  s.add("a");
  return static_cast<int>(x.size());
}
int b5(S &s) {
  const std::string &x = s[0, 1];
  s.add("a");
  // expected-error@+1 {{'x' was taken from 's' before the call to 'add', which may change what 's' owns [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.size());
}
int a4() {
  int n = 0;
  for (auto &x : make().items())
    n += static_cast<int>(x.size());
  return n;
}
std::expected<S, int> load(int);
int a5() {
  int n = 0;
  for (auto &x : load(1).value().items())
    n += static_cast<int>(x.size());
  return n;
}
int b6() {
  const auto &x = load(1).value().items();
  // expected-error@+1 {{'x' points into a temporary 'std::expected<S, int>', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.size());
}
int b7() {
  auto r = load(1).transform(
      [](const S &s) -> std::string_view { return s.first(); });
  // expected-error@+1 {{'r' points into a temporary 'std::expected<S, int>', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return r ? static_cast<int>(r->size()) : 0;
}
int a6() {
  auto r = load(1);
  auto t =
      r.transform([](const S &s) -> std::string_view { return s.first(); });
  return t ? static_cast<int>(t->size()) : 0;
}
int b8() {
  auto r = load(1);
  auto t =
      r.transform([](const S &s) -> std::string_view { return s.first(); });
  if (r)
    r->add("x");
  // expected-error@+1 {{'t' was taken from 'r' before the call to 'add', which may change what 'r' owns [weavec-safe:stale-borrow]}}
  return t ? static_cast<int>(t->size()) : 0;
}
int b9(std::optional<S> o) {
  auto t = o.and_then(
      [](S &s) -> std::optional<std::string_view> { return s.first(); });
  o.reset();
  // expected-error@+1 {{'t' points into 'o', which 'reset' may have changed [weavec-safe:stale-borrow]}}
  return t ? static_cast<int>(t->size()) : 0;
}
#ifdef __cpp_lib_ranges_enumerate
int c1(std::vector<std::string> v) {
  int n = 0;
  // expected-error@+1 {{the loop over 'v | std::views::enumerate' continues after 'push_back' may have changed 'v' [weavec-safe:stale-borrow]}}
  for (const auto &[i, s] : v | std::views::enumerate) {
    v.push_back(s);
    // expected-error@+1 {{'[i, s]' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
    n += static_cast<int>(i);
  }
  return n;
}
#endif
#ifdef __cpp_lib_ranges_zip
#ifndef _LIBCPP_VERSION
int c2(std::vector<std::string> v) {
  std::string_view last;
  for (const auto &[a, b] : v | std::views::adjacent<2>)
    last = b;
  v.clear();
  // expected-error@+1 {{'last' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(last.size());
}
int a7(std::vector<std::string> v) {
  std::string last;
  for (const auto &[a, b] : v | std::views::adjacent<2>)
    last = b;
  v.clear();
  return static_cast<int>(last.size());
}
#endif
int a9(std::vector<std::string> v) {
  auto z = std::views::zip(v, v);
  v.clear();
  int n = 0;
  for (auto [a, b] : z)
    n += static_cast<int>(a.size());
  return n;
}
#endif
int c4(std::vector<std::string> v) {
  std::string_view s = auto(v)[0];
  // expected-error@+1 {{'s' points into a temporary 'std::vector<std::string>', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return static_cast<int>(s.size());
}
int a8(std::vector<std::string> v) {
  for (const std::string &s : auto(v))
    v.push_back(s);
  return static_cast<int>(v.size());
}
int c7(std::vector<std::string> v) {
  auto r = std::ranges::find_last(v, "a");
  v.push_back("b");
  // expected-error@+1 {{'r' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  return r.empty() ? 0 : static_cast<int>(r.front().size());
}
