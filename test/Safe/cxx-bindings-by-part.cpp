// RFC 0053, amendment 269: the names of a structured binding are moved, and
// borrowed from, one by one.
//
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <memory>
#include <string>
#include <tuple>
#include <utility>
struct Node;
using Link = std::shared_ptr<const Node>;
struct Node {
  Link left, right;
  std::size_t size = 0;
};
using Two = std::pair<Link, Link>;
Link keep(Link a);
Two both();
std::tuple<Link, Link> both2();
struct S2 {
  Link x, y;
};
S2 both3();
Two f1() {
  auto [a, b] = both();
  return {std::move(a), keep(std::move(b))};
}
Two f2() {
  auto [a, b] = both();
  return {std::move(a), std::move(b)};
}
Two f3() {
  auto [a, b] = both();
  return Two(std::move(a), keep(b));
}
Two f4() {
  auto [a, b] = both2();
  return {std::move(a), keep(std::move(b))};
}
Two f5() {
  auto [a, b] = both3();
  return {std::move(a), keep(std::move(b))};
}
Two f6() {
  auto [a, b] = both();
  return {a, keep(std::move(b))};
}
using TS = std::pair<std::string, std::string>;
TS bs();
std::string keeps(std::string);
TS f7() {
  auto [a, b] = bs();
  return {std::move(a), keeps(std::move(b))};
}
struct Own {
  std::unique_ptr<int> p, q;
};
using TU = std::pair<std::unique_ptr<int>, std::unique_ptr<int>>;
TU bu();
std::unique_ptr<int> ku(std::unique_ptr<int>);
TU f8() {
  auto [a, b] = bu();
  return {std::move(a), ku(std::move(b))};
}
TS f9() {
  auto p = bs();
  return {std::move(p.first), keeps(std::move(p.second))};
}
TS g1() {
  auto p = bs();
  // expected-error@+1 {{'std::move(p.first)' points into 'p.first', which 'basic_string' may change before it is used [weavec-safe:stale-borrow]}}
  return {std::move(p.first), keeps(std::move(p.first))};
}
TS g2() {
  auto [a, b] = bs();
  // expected-error@+1 {{'std::move(a)' points into 'a', which 'basic_string' may change before it is used [weavec-safe:stale-borrow]}}
  return {std::move(a), keeps(std::move(a))};
}
std::size_t h1() {
  auto [a, b] = bs();
  std::string &r = a;
  std::string c = std::move(b);
  return r.size() + c.size();
}
std::size_t h2() {
  auto [a, b] = bs();
  std::string_view r = a;
  std::string c = std::move(b);
  return r.size() + c.size();
}
std::size_t h3() {
  auto [a, b] = bs();
  std::string_view r = a;
  std::string c = std::move(a);
  // expected-error@+1 {{'r' points into 'a', which was moved [weavec-safe:stale-borrow]}}
  return r.size() + c.size();
}
std::size_t h4() {
  auto [a, b] = bs();
  std::string_view r = a;
  std::string c = keeps(std::move(b));
  return r.size() + c.size();
}
