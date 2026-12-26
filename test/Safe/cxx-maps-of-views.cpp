// RFC 0053, amendment 80: a map made from a list, or from pairs, holds what the
// pairs' parts do: it makes its own pairs from them.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
using Names = std::map<int, std::string_view>;
std::size_t literal() {
  const Names names{{1, "one"}, {2, "two"}};
  return names.at(1).size();
}
std::size_t owned() {
  std::string s = "x";
  std::map<int, std::string> names{{1, s}};
  s = "y";
  return names[1].size();
}
std::size_t made() {
  std::string s = "x";
  Names names{{1, s}, {2, "two"}};
  s = "y";
  return names[1].size(); // expected-error {{'names' points into 's', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t keyed() {
  std::string s = "x";
  std::unordered_map<std::string_view, int> names = {{s, 1}};
  s = "y";
  return names.begin()->first.size(); // expected-error {{'names' points into 's', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t nested() {
  std::string s = "x";
  std::map<int, std::vector<std::string_view>> names{{1, {s}}};
  s = "y";
  return names[1][0].size(); // expected-error {{'names' points into 's', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t assigned() {
  std::string s = "x";
  Names names;
  names = {{1, s}};
  s = "y";
  return names[1].size(); // expected-error {{'names' points into 's', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
Names returned() {
  std::string s = "x";
  return {{1, s}}; // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
