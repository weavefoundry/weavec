// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 167: the elements of a tuple or a pair are parts of it, as
// the members of a struct are: one changes while another is borrowed.
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include <weavec.h>
namespace n_t {
int f(std::vector<int> &a, std::string &b) { a.push_back(1); b += "x"; return 0; }
int g(std::vector<int> &a, const std::string &b) { a.push_back(1); return (int)b.size(); }
int h(std::vector<int> &a, const int &b) { a.push_back(1); return b; }
int ok1(std::tuple<std::vector<int>, std::string> &t) { return f(std::get<0>(t), std::get<1>(t)); }
int ok2() {
  std::tuple<std::vector<int>, std::string, int> t;
  std::string_view v = std::get<1>(t);
  std::get<0>(t).push_back(2);
  std::get<int>(t) = 4;
  return (int)v.size() + g(std::get<0>(t), std::get<std::string>(t));
}
int ok3() {
  std::tuple<std::vector<int>, std::string> t;
  auto &[a, b] = t;
  std::string_view v = b;
  a.push_back(3);
  return (int)v.size() + f(a, b);
}
int bad1(std::tuple<std::vector<int>, std::string> &t) {
  return h(std::get<0>(t), std::get<0>(t)[0]); // expected-error {{'std::get<0>(t)[0]' points into 'std::get<0>(t)', which 'h' may change [weavec-safe:call-alias]}}
}
int bad2() {
  std::tuple<std::vector<int>, std::string> t;
  std::string_view v = std::get<1>(t);
  std::get<1>(t) = "other";
  return (int)v.size(); // expected-error {{'v' points into 'std::get<1>(t)', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
int bad3() {
  std::tuple<std::vector<int>, std::string> t;
  std::string_view v = std::get<1>(t);
  t = {};
  return (int)v.size(); // expected-error {{'v' points into 't', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
int bad4() {
  std::tuple<std::vector<int>, std::vector<int>> t;
  const int &x = std::get<1>(t)[0];
  std::get<1>(t).push_back(1);
  return x; // expected-error {{'x' points into 'std::get<1>(t)', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int bad5(std::tuple<std::vector<int>, std::string> &t) {
  auto &[a, b] = t;
  const int &x = a[0];
  std::get<0>(t).clear();
  return x; // expected-error {{'x' points into 'std::get<0>(t)', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void sink(std::vector<int> v);
int bad6() {
  std::tuple<std::vector<int>, std::string> t;
  sink(std::move(std::get<0>(t)));
  std::get<1>(t) += "x";
  return (int)std::get<0>(t).size(); // expected-error {{''std::get<0>(t)'' is used after it was moved [weavec-safe:owner-moved]}}
}
int two(std::tuple<std::vector<int> &, const int &> t) {
  return h(std::get<0>(t), std::get<1>(t)); // expected-error {{'std::get<0>(t)', which 'h' may change, may be 'std::get<1>(t)' [weavec-safe:call-alias]}}
}
int bad8() {
  std::vector<int> v{1};
  std::tuple<std::vector<int> &, const int &> t{v, v[0]};
  return h(std::get<0>(t), std::get<1>(t)); // expected-error {{'std::get<1>(t)' points into 'v', which 'h' may change through 'std::get<0>(t)' [weavec-safe:call-alias]}}
}
int bad9() {
  std::tuple<std::unique_ptr<std::string>, int> t{std::make_unique<std::string>("a"), 1};
  std::string_view v = *std::get<0>(t);
  std::get<0>(t).reset();
  return (int)v.size(); // expected-error {{'v' points into 'std::get<0>(t)', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
std::string_view bad10() {
  std::tuple<int, std::string> t;
  return std::get<1>(t); // expected-error {{what is returned points into 'std::get<1>(t)', which does not outlive the function [weavec-safe:escape]}}
}
}
namespace n_s {
struct Reader { unsigned &at; std::span<const int> all; };
struct Commands { std::vector<std::vector<int>> queue; };
static Reader reader(unsigned &at, const std::vector<int> &all) { return {at, all}; }
static Commands &commands(Commands &c) { return c; }
void run(Reader r, Commands &c);
struct A {
  unsigned at; Commands c;
  void m(const std::vector<int> &all) { run(reader(at, all), commands(c)); }
};
struct B {
  std::tuple<unsigned, Commands> states;
  void m1(const std::vector<int> &all) { run(reader(std::get<0>(states), all), std::get<1>(states)); }
  void m2(const std::vector<int> &all) { run({std::get<0>(states), all}, std::get<1>(states)); }
  void m3(const std::vector<int> &all) { run(reader(std::get<0>(states), all), commands(std::get<1>(states))); }
};
struct C {
  A states;
  void m1(const std::vector<int> &all) { run(reader(states.at, all), states.c); }
  void m2(const std::vector<int> &all) { run({states.at, all}, states.c); }
  void m3(const std::vector<int> &all) { run(reader(states.at, all), commands(states.c)); }
};
void l1(const std::vector<int> &all) {
  std::tuple<unsigned, Commands> states;
  run(reader(std::get<0>(states), all), std::get<1>(states));
}
void l3(const std::vector<int> &all) {
  std::tuple<unsigned, Commands> states;
  run(reader(std::get<0>(states), all), commands(std::get<1>(states)));
}
int grow(std::vector<int> &a, const int &b) { a.push_back(1); return b; }
struct N {
  std::tuple<std::tuple<std::vector<int>, std::vector<int>>, std::vector<int>> all;
  int bad() { return grow(std::get<0>(std::get<0>(all)), std::get<0>(std::get<0>(all))[0]); } // expected-error {{'std::get<0>(std::get<0>(all))[0]' points into 'all', which 'grow' may change through 'std::get<0>(std::get<0>(all))' [weavec-safe:call-alias]}}
  static int inner(std::tuple<std::vector<int>, std::vector<int>> &t, const int &b) { std::get<1>(t).clear(); return b; }
  int bad2() { return inner(std::get<0>(all), std::get<1>(std::get<0>(all))[0]); } // expected-error {{'std::get<1>(std::get<0>(all))[0]' points into 'all', which 'inner' may change through 'std::get<0>(all)' [weavec-safe:call-alias]}}
  int bad3() {
    auto &in = std::get<0>(all);
    const int &x = std::get<1>(in)[0];
    all = {};
    return x; // expected-error {{'x' points into 'all', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  }
  int bad4() {
    auto &in = std::get<0>(all);
    const int &x = std::get<1>(in)[0];
    in = {};
    return x; // expected-error {{'x' points into 'all', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  }
};
int rows(std::vector<std::tuple<std::vector<int>, std::vector<int>>> &all) {
  int n = 0;
  for (auto &[a, b] : all) {
    const int &x = b[0];
    a.push_back(1);
    n += x + grow(a, b[0]);
  }
  return n;
}
int rows2(std::vector<std::tuple<std::vector<int>, std::vector<int>>> &all) {
  int n = 0;
  for (auto &[a, b] : all)
    n += grow(b, b[0]); // expected-error {{'b[0]' points into 'all', which 'grow' may change through 'b' [weavec-safe:call-alias]}}
  return n;
}
int rows3(std::vector<std::tuple<std::vector<int>, std::vector<int>>> &all) {
  return grow(std::get<0>(all[0]), std::get<1>(all[1])[0]);
}
int rows4(std::vector<std::tuple<std::vector<int>, std::vector<int>>> &all) {
  return grow(std::get<0>(all[0]), std::get<0>(all[1])[0]); // expected-error {{'std::get<0>(all[1])[0]' points into 'all', which 'grow' may change through 'std::get<0>(all[0])' [weavec-safe:call-alias]}}
}
}
