// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 167: a tuple made of the elements of others is a view of what
// their elements are views of, not of those tuples.
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
std::tuple<int, std::string> ok1(const std::string &a) { return std::tuple_cat(std::tuple<int>(1), std::tuple<std::string>(a)); }
std::tuple<unsigned, unsigned &> ok2(unsigned &a) { return std::tuple_cat(std::tuple<unsigned>(1), std::tuple<unsigned &>(a)); }
std::tuple<unsigned, unsigned &> bad1(unsigned a) { return std::tuple_cat(std::tuple<unsigned>(1), std::tuple<unsigned &>(a)); } // expected-error {{what is returned points into 'a', which does not outlive the function [weavec-safe:escape]}}
std::tuple<unsigned, std::string_view> bad2(std::string a) { return std::tuple_cat(std::tuple<unsigned>(1), std::tuple<std::string_view>(a)); } // expected-error {{what is returned points into 'a', which does not outlive the function [weavec-safe:escape]}}
int bad3() {
  std::vector<int> v{1};
  auto t = std::tuple_cat(std::tie(v[0]), std::make_tuple(2));
  v.push_back(1);
  return std::get<0>(t); // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int bad4() {
  std::vector<int> v{1};
  auto a = std::tie(v[0]);
  auto t = std::tuple_cat(a, a);
  v.push_back(1);
  return std::get<1>(t); // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int ok3() {
  std::vector<int> v{1};
  auto a = std::make_tuple(v[0]);
  auto t = std::tuple_cat(a, a);
  v.push_back(1);
  return std::get<1>(t);
}
int bad5() {
  auto t = std::forward_as_tuple(std::string("a"), 1);
  return (int)std::get<0>(t).size(); // expected-error {{'t' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
int bad6() {
  auto t = std::tuple_cat(std::forward_as_tuple(std::string("a")), std::make_tuple(1));
  return (int)std::get<0>(t).size(); // expected-error {{'t' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
