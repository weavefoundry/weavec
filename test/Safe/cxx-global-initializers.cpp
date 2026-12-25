// RFC 0046 amendment 26: what makes a global is checked as code, and a
// 'thread_local' view points into nothing that ends before it.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>
struct User {
  int id = 0;
  std::string name;
};
thread_local std::string buffer;
std::string &per() {
  return buffer;
}
std::string make();
std::string_view first(const std::string &s) {
  return s;
}
std::string_view other();
const std::string Kept1 = "a";
const std::string_view Kept2 = Kept1;
const std::string_view Kept3 = "lit";
const std::map<std::string, int> Kept5 = {{"a", 1}};
thread_local std::string_view Kept6 = "a";
thread_local std::vector<std::string_view> Kept7 = {"a", "b"};
const std::span<const int> Kept11 = [] {
  static constexpr int a[] = {1, 2};
  return std::span<const int>(a);
}();
const auto Kept12 = [](int a) {
  std::string s = "x";
  std::string_view v = s;
  return (int)v.size() + a;
};
const std::string_view Kept13 = first(Kept1);
const std::string_view Ended1 = make(); // expected-error {{every thread can reach the global 'Ended1', and 'std::string_view' is not safe to share [weavec-safe:thread-share]}}
thread_local std::string_view Ended2 = make(); // expected-error {{'Ended2' would keep a borrow of a temporary 'std::string', which ends before it [weavec-safe:escape]}}
thread_local std::string_view Ended3 = std::string("a") + "b"; // expected-error {{'Ended3' would keep a borrow of a temporary 'basic_string<char, std::char_traits<char>, std::allocator<char>>', which ends before it [weavec-safe:escape]}}
const std::string_view Ended4 = first(make()); // expected-error {{every thread can reach the global 'Ended4', and 'std::string_view' is not safe to share [weavec-safe:thread-share]}}
const std::string &Ended5 = per(); // expected-error {{every thread can reach the global 'Ended5', and 'const std::string &' is not safe to share [weavec-safe:thread-share]}}
const std::string &Ended6 = buffer; // expected-error {{every thread can reach the global 'Ended6', and 'const std::string &' is not safe to share [weavec-safe:thread-share]}}
const std::string_view Ended7 = buffer; // expected-error {{every thread can reach the global 'Ended7', and 'std::string_view' is not safe to share [weavec-safe:thread-share]}}
const std::string *const Ended8 = &buffer; // expected-error {{every thread can reach the global 'Ended8', and 'const std::string *' is not safe to share [weavec-safe:thread-share]}}
const std::string *const Ended9 = &per(); // expected-error {{every thread can reach the global 'Ended9', and 'const std::string *' is not safe to share [weavec-safe:thread-share]}}
thread_local std::vector<std::string_view> Ended10 = {"a", make()}; // expected-error {{'Ended10' would keep a borrow of a temporary 'std::string', which ends before it [weavec-safe:escape]}}
thread_local const std::string *Ended11 = // expected-error {{'Ended11' would keep a borrow of a temporary 'std::unique_ptr<const std::string>', which ends before it [weavec-safe:escape]}}
    std::make_unique<const std::string>("a").get();
thread_local const int &Ended12 = std::vector<int>{1}[0]; // expected-error {{'Ended12' would keep a borrow of a temporary 'std::vector<int>', which ends before it [weavec-safe:escape]}}
const int Ended13 = [] {
  std::vector<int> v{1};
  int &x = v[0];
  v.push_back(2);
  return x; // expected-error {{'x' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}();
struct S {
  static inline thread_local std::string_view v = make(); // expected-error {{'v' would keep a borrow of a temporary 'std::string', which ends before it [weavec-safe:escape]}}
};
int f() {
  static thread_local std::string_view v = make(); // expected-error {{'v' would keep a borrow of a temporary 'std::string', which ends before it [weavec-safe:escape]}}
  return (int)v.size();
}
int h() {
  static const std::string &v = per(); // expected-error {{every thread can reach the global 'v', and 'const std::string &' is not safe to share [weavec-safe:thread-share]}}
  return (int)v.size();
}
struct V {
  std::string_view v;
};
thread_local V Ended14{make()}; // expected-error {{'Ended14' would keep a borrow of a temporary 'std::string', which ends before it [weavec-safe:escape]}}
thread_local V Ended15 = {.v = make()}; // expected-error {{'Ended15' would keep a borrow of a temporary 'std::string', which ends before it [weavec-safe:escape]}}
thread_local std::unique_ptr<int> p1 = std::make_unique<int>(1);
thread_local std::unique_ptr<int> p2 = std::move(p1);
int k(std::string_view a) {
  static thread_local std::string_view v = a; // expected-error {{'v' would keep a borrow of 'a', which ends before it [weavec-safe:escape]}}
  return (int)v.size();
}
int k2(const std::string &a) {
  static thread_local const std::string &v = a; // expected-error {{'v' would keep a borrow of 'a', which ends before it [weavec-safe:escape]}}
  return (int)v.size();
}
int k3() {
  std::string a;
  static thread_local std::string_view v = a; // expected-error {{'v' would keep a borrow of 'a', which ends before it [weavec-safe:escape]}}
  return (int)v.size();
}
int k4(int n) {
  static thread_local const int start = n;
  return start;
}
const std::string Ended16 = [] {
  std::string s;
  std::string t = std::move(s);
  return s; // expected-error {{'s' is used after it was moved [weavec-safe:owner-moved]}}
}();
