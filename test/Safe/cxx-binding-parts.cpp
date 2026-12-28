// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 167: a structured binding names a part of what it binds, and
// `std::get<I>` an element: each is borrowed, changed and moved on its own.
#include <weavec.h>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
int f(std::vector<int> &a, std::string &b) { a.push_back(1); b += "x"; return 0; }
void sink(std::vector<int> v);
int ok3() {
  std::pair<std::vector<int>, std::string> t;
  auto &[a, b] = t;
  std::string_view v = b;
  a.push_back(3);
  return (int)v.size() + f(a, b);
}
int bad6() {
  std::pair<std::vector<int>, std::string> t;
  sink(std::move(std::get<0>(t)));
  std::get<1>(t) += "x";
  return (int)std::get<0>(t).size(); // expected-error {{''std::get<0>(t)'' is used after it was moved [weavec-safe:owner-moved]}}
}
int bad7() {
  std::pair<std::vector<int>, std::string> t;
  sink(std::move(t.first));
  return (int)t.first.size(); // expected-error {{'first' is used after it was moved [weavec-safe:owner-moved]}}
}
int bad8() {
  std::pair<std::vector<int>, std::string> t;
  auto &[a, b] = t;
  sink(std::move(a));
  return (int)a.size(); // expected-error {{'a' is used after it was moved [weavec-safe:owner-moved]}}
}
int bad9() {
  std::tuple<std::vector<int>, std::string> t;
  auto &[a, b] = t;
  sink(std::move(a));
  return (int)a.size(); // expected-error {{'a' is used after it was moved [weavec-safe:owner-moved]}}
}
int bad10() {
  std::tuple<std::vector<int>, std::string> t;
  auto [a, b] = t;
  sink(std::move(a));
  return (int)a.size(); // expected-error {{'a' is used after it was moved [weavec-safe:owner-moved]}}
}
struct Two { std::vector<int> a; std::string b; std::vector<int> c; };
int ok4(Two &two) {
  auto &[a, b, c] = two;
  const int &x = c[0];
  a.push_back(1);
  return x + f(a, b);
}
int bad11(Two &two) {
  auto &[a, b, c] = two;
  const int &x = c[0];
  two.c.push_back(1);
  return x; // expected-error {{'x' points into 'two.c', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int bad12(Two &two) {
  auto &[a, b, c] = two;
  const int &x = c[0];
  two = Two{};
  return x; // expected-error {{'x' points into 'two', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
int bad13(Two two) {
  auto &[a, b, c] = two;
  const int &x = two.c[0];
  c.push_back(1);
  return x; // expected-error {{'x' points into 'two.c', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int g(std::vector<int> &a, const int &b) { a.push_back(1); return b; }
int bad14(Two two) {
  auto &[a, b, c] = two;
  return g(c, two.c[0]); // expected-error {{'two.c[0]' points into 'two.c', which 'g' may change through 'c' [weavec-safe:call-alias]}}
}
int ok5(std::vector<Two> &all) {
  int n = 0;
  for (auto &[a, b, c] : all) {
    const int &x = c[0];
    a.push_back(x);
    n += g(a, c[0]) + f(a, b);
  }
  return n;
}
int bad15(std::vector<Two> &all) {
  int n = 0;
  for (auto &[a, b, c] : all) { // expected-error {{the loop over 'all' continues after 'push_back' may have changed 'all' [weavec-safe:stale-borrow]}}
    const int &x = c[0];
    all.push_back({});
    n += x; // expected-error {{'x' points into 'all', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  }
  return n;
}
int ok6(std::tuple<std::vector<int>, std::string> t) {
  auto &[a, b] = t;
  const int &x = a[0];
  b += "x";
  return x + f(a, b);
}
int bad16(std::tuple<std::vector<int>, std::string> t) {
  auto &[a, b] = t;
  const int &x = a[0];
  std::get<0>(t).clear();
  return x; // expected-error {{'x' points into 'std::get<0>(t)', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::vector<int> &bad17() {
  Two two;
  auto &[a, b, c] = two;
  return c; // expected-error {{a reference to 'two.c' is returned, and it does not outlive the function [weavec-safe:escape]}}
}
struct Box { std::unique_ptr<int> p; };
int ok7() {
  std::tuple<std::unique_ptr<int>, std::unique_ptr<int>> t{std::make_unique<int>(1), std::make_unique<int>(2)};
  auto x = std::move(std::get<0>(t));
  int n = *x + *std::get<1>(t);
  std::get<0>(t) = std::make_unique<int>(3);
  n += *std::get<0>(t);
  auto y = std::move(t);
  return n + *std::get<0>(y);
}
int bad18() {
  std::tuple<std::unique_ptr<int>, std::unique_ptr<int>> t{std::make_unique<int>(1), std::make_unique<int>(2)};
  auto x = std::move(std::get<0>(t));
  auto y = std::move(t); // expected-error {{'t' is used while 'std::get<0>(t)' is moved [weavec-safe:owner-moved]}}
  return *x;
}
int bad19() {
  std::tuple<std::unique_ptr<int>, std::unique_ptr<int>> t{std::make_unique<int>(1), std::make_unique<int>(2)};
  auto y = std::move(t);
  return *std::get<1>(t); // expected-error {{'t' is used after it was moved [weavec-safe:owner-moved]}}
}
void take(std::unique_ptr<int> a, std::unique_ptr<int> b);
void ok8(std::tuple<std::unique_ptr<int>, std::unique_ptr<int>> t) {
  take(std::get<0>(std::move(t)), std::get<1>(std::move(t)));
}
void ok9(std::tuple<std::unique_ptr<int>, std::unique_ptr<int>> t) {
  take(std::move(std::get<0>(t)), std::move(std::get<1>(t)));
}
void ok10(std::tuple<std::unique_ptr<int>, std::unique_ptr<int>> t) {
  std::apply([](auto &&...each) { take(std::move(each)...); }, std::move(t));
}
int bad20(std::pair<std::unique_ptr<int>, std::unique_ptr<int>> t) {
  auto a = std::get<0>(std::move(t));
  auto b = std::get<1>(std::move(t));
  return *a + *b + *std::get<0>(t); // expected-error {{''std::get<0>(t)'' is used after it was moved [weavec-safe:owner-moved]}}
}
void sink2(std::tuple<std::unique_ptr<int>, std::unique_ptr<int>> t);
int bad21(std::tuple<std::unique_ptr<int>, std::unique_ptr<int>> t) {
  auto a = std::get<0>(std::move(t));
  sink2(std::move(t)); // expected-error {{'t' is used while 'std::get<0>(t)' is moved [weavec-safe:owner-moved]}}
  return *a;
}
