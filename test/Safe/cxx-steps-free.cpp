// RFC 0053 amendment 55: std::begin(v), std::next(it), std::size(v) and the like
// run no code of the elements' class, nor does a copy the compiler wrote of a
// class that has none of its own: a borrow into a global stays.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <iterator>
#include <memory>
#include <ranges>
#include <string>
#include <utility>
#include <vector>
struct P {
  std::string name;
  explicit P(std::string n) : name(std::move(n)) {}
};
static thread_local std::vector<P> mine;
static thread_local P one{"a"};
int a1() {
  const std::string &f = mine[0].name;
  for (auto it = std::begin(mine); it != std::end(mine); ++it)
    if (it->name == "x")
      return 1;
  return f.size();
}
int a2(std::vector<P> &v) {
  const std::string &f = mine[0].name;
  auto it = std::begin(v);
  auto n = std::next(it);
  std::advance(n, 1);
  auto d = std::distance(it, n);
  auto p = std::prev(n);
  return f.size() + d + std::size(v) + p->name.size() + std::empty(v);
}
int a3(P (&v)[3]) {
  const std::string &f = mine[0].name;
  int n = 0;
  for (auto *p = std::begin(v); p != std::end(v); ++p)
    n += p->name.size();
  return n + f.size() + std::size(v);
}
int a4(const std::vector<P> &v) {
  const std::string &f = mine[0].name;
  auto r = std::rbegin(v);
  auto e = std::cend(v);
  auto c = std::cbegin(v);
  return f.size() + (r != std::rend(v)) + (c != e) + std::data(v)->name.size();
}
int a5(const std::vector<P> &v) {
  const std::string &f = mine[0].name;
  auto it = std::ranges::begin(v);
  auto n = std::ranges::next(it);
  auto s = std::ranges::size(v);
  return f.size() + (n != std::ranges::end(v)) + s;
}
struct D {
  std::string s;
  D(std::string t) : s(t) {}
  ~D() { mine.clear(); }
};
int b1(std::vector<D> &v, std::vector<D> &w) {
  const std::string &f = mine[0].name;
  std::swap(v[0], v[1]);
  return f.size(); // expected-error {{'f' points into the global 'mine', which the call to 'swap' may change [weavec-safe:stale-borrow]}}
}
int b2(std::vector<D> &v) {
  const std::string &f = mine[0].name;
  auto n = std::next(v.begin());
  return f.size() + n->s.size();
}
int b3(std::vector<D> &v) {
  const std::string &f = mine[0].name;
  {
    D d = v.front();
  }
  return f.size(); // expected-error {{'f' points into the global 'mine', which the call to 'D' may change [weavec-safe:stale-borrow]}}
}
struct Rng {
  std::vector<int> v;
  auto begin() {
    mine.clear();
    return v.begin();
  }
  auto end() { return v.end(); }
};
int b4(Rng &v) {
  const std::string &f = mine[0].name;
  auto n = std::begin(v);
  return f.size() + *n; // expected-error {{'f' points into the global 'mine', which the call to 'begin' may change [weavec-safe:stale-borrow]}}
}
int a6(P &p) {
  const std::string &f = mine[0].name;
  P m = p;
  const P n = std::move(m);
  return f.size() + n.name.size();
}
int b5(D &d) {
  const std::string &f = mine[0].name;
  D e = d;
  return f.size() + e.s.size(); // expected-error {{'f' points into the global 'mine', which the call to 'D' may change [weavec-safe:stale-borrow]}}
}
int r1(const std::vector<P> &v) {
  const std::string &f = mine[0].name;
  auto it = std::ranges::begin(v);
  return f.size() + (it == v.end());
}
int r2(const std::vector<P> &v) {
  const std::string &f = mine[0].name;
  auto it = std::ranges::next(v.begin());
  return f.size() + (it == v.end());
}
int r3(const std::vector<P> &v) {
  const std::string &f = mine[0].name;
  auto it = std::ranges::size(v);
  return f.size() + it;
}
int r4(const std::vector<P> &v) {
  const std::string &f = mine[0].name;
  auto it = std::ranges::end(v);
  return f.size() + (it == v.end());
}
int r5(std::vector<P> &v) {
  const std::string &f = mine[0].name;
  auto it = std::ranges::distance(v);
  return f.size() + it;
}
