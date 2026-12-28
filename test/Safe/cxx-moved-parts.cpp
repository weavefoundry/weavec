// RFC 0053, amendment 134: what a pointer in an element or a pointee owns, and
// was borrowed, is borrowed where the pointer is moved to, and ends where no
// one says that. `std::get<0>(pair)` is `pair.first`.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <map>
#include <memory>
#include <queue>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
struct Node {
  std::string text;
  std::vector<std::string> names;
  std::vector<std::unique_ptr<Node>> kids;
  std::unique_ptr<Node> next;
  void cut() { next.reset(); }
};
using P = std::unique_ptr<Node>;
std::size_t a1(P &n) {
  std::string &s = n->next->text;
  P m = std::move(n->next);
  m.reset();
  return s.size(); // expected-error {{'s' points into 'm', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t a2(P &n) {
  std::string &s = n->next->text;
  n->next = std::move(n->kids[0]);
  return s.size(); // expected-error {{'s' points into 'n', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t a3(P &n) {
  std::string &s = n->kids[0]->text;
  n->next = std::move(n->kids[0]);
  n->next.reset();
  return s.size(); // expected-error {{'s' points into 'n', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t a4(Node &n) {
  std::string &s = n.kids[0]->text;
  n.next = std::move(n.kids[0]);
  n.next.reset();
  return s.size(); // expected-error {{'s' points into 'n.next', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t a5(Node &n) {
  std::string &s = n.next->text;
  P m = std::move(n.next);
  m.reset();
  return s.size(); // expected-error {{'s' points into 'm', which 'reset' may have changed [weavec-safe:stale-borrow]}} // expected-error {{'next' is left moved when the function returns [weavec-safe:owner-moved]}}
}
std::size_t a6(std::vector<P> &v) {
  std::string &s = v[0]->text;
  P m = std::move(v[0]);
  m.reset();
  return s.size(); // expected-error {{'s' points into 'm', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t a7(P &n) {
  std::string &s = n->next->text;
  {
    P m = std::move(n->next);
  }
  return s.size(); // expected-error {{'s' points into 'm', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t b1(std::pair<Node, Node> &two) {
  std::string &s = two.first.next->text;
  std::get<0>(two).cut();
  return s.size(); // expected-error {{'s' points into 'two.first', which 'cut' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t b2(std::pair<Node, Node> &two) {
  std::string &s = std::get<0>(two).next->text;
  two.first.cut();
  return s.size(); // expected-error {{'s' points into 'two.first', which 'cut' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t b3(std::tuple<Node, Node> &two) {
  std::string &s = std::get<0>(two).next->text;
  std::get<0>(two).cut();
  return s.size(); // expected-error {{'s' points into 'std::get<0>(two)', which 'cut' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t b4(std::pair<Node, Node> &two) {
  std::string &s = two.first.next->text;
  std::get<0>(two).next.reset();
  return s.size(); // expected-error {{'s' points into 'two.first', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t b5(std::pair<Node, Node> &two) {
  std::string &s = two.first.text;
  std::string &t = std::get<0>(two).text;
  t = "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx";
  return s.size();
}
std::size_t b6(std::pair<std::vector<std::string>, int> &two) {
  std::string &s = two.first[0];
  std::get<0>(two).clear();
  return s.size(); // expected-error {{'s' points into 'two.first', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t b7(std::pair<std::vector<std::string>, int> &two) {
  std::string &s = two.first[0];
  auto &[x, y] = two;
  x.clear();
  return s.size(); // expected-error {{'s' points into 'two.first', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t given(std::vector<P> &v);
void sink(P p);
std::size_t lost(std::vector<P> &v) {
  std::string &s = v[0]->text;
  sink(std::move(v[0]));
  return s.size(); // expected-error {{'s' points into 'v', and 'v[0]' was moved [weavec-safe:stale-borrow]}}
}
std::size_t emplaced(std::map<std::string, P> &m, P p) {
  std::string &s = p->text;
  m.emplace("x", std::move(p));
  m.clear();
  return s.size(); // expected-error {{'s' points into 'p', which was moved [weavec-safe:stale-borrow]}}
}
P pass(P p);
struct Bag {
  std::vector<P> all;
  std::map<std::string, P> by;
  void add(P p) { all.push_back(std::move(p)); }
};
void o1(std::vector<P> &v) {
  for (auto &k : v)
    sink(std::move(k));
  v.clear();
}
void o2(std::vector<P> &v, std::vector<P> &w) {
  for (auto &k : v)
    w.push_back(std::move(k));
  v.clear();
}
void o3(std::vector<P> &v, Bag &b) {
  for (auto &k : v)
    b.add(std::move(k));
  v.clear();
}
std::size_t o4(std::vector<P> &v) {
  P p = std::move(v.back());
  v.pop_back();
  std::string &s = p->text;
  v.clear();
  return s.size();
}
std::size_t o5(P &n) {
  Node &c = *n->next;
  P m = std::move(n->next);
  c.text = "x";
  return m->text.size();
}
std::size_t o6(P &n, Bag &b) {
  Node &c = *n->next;
  b.all.push_back(std::move(n->next));
  c.text = "x";
  return c.text.size();
}
void o7(P &n) {
  n->next = std::move(n->next->next);
}
void o8(P &n) {
  P rest = std::move(n->next);
  while (rest) {
    P after = std::move(rest->next);
    rest->next = std::move(n->next);
    n->next = std::move(rest);
    rest = std::move(after);
  }
}
void o9(P &n) {
  P tail = std::move(n->kids.back());
  n->kids.pop_back();
  tail->kids.push_back(std::move(n->next));
  n->next = std::move(tail);
}
Node *o10(Bag &b WEAVEC_LIFETIMEBOUND, P p) {
  Node *raw = p.get();
  b.by["x"] = std::move(p);
  return raw;
}
Node &o11(Bag &b WEAVEC_LIFETIMEBOUND, P p) {
  Node &raw = *p;
  b.by.emplace("x", std::move(p));
  return raw; // expected-error {{'raw' points into 'p', which was moved [weavec-safe:stale-borrow]}} // expected-error {{what is returned points into 'p', which does not outlive the function [weavec-safe:escape]}}
}
void o12(std::queue<P> &q, P &root) {
  q.push(std::move(root));
  while (!q.empty()) {
    P at = std::move(q.front());
    q.pop();
    for (auto &k : at->kids)
      q.push(std::move(k));
  }
}
void o13(std::pair<std::vector<std::string>, std::vector<std::string>> &p) {
  for (auto &s : std::get<0>(p))
    std::get<1>(p).push_back(s);
  for (auto &s : p.first)
    p.second.push_back(s);
}
void o14(std::map<std::string, std::pair<std::vector<std::string>,
                                         std::vector<std::string>>> &m) {
  for (auto &[k, p] : m)
    for (auto &s : p.first)
      p.second.push_back(s);
}
void o17(P a) {
  auto b = pass(std::move(a->next));
  a->next = std::move(b);
  a->next->text = a->text;
}
void o18(std::vector<P> &v, std::size_t i, std::size_t j) {
  std::swap(v[i], v[j]);
  v[i] = std::move(v[j]);
}
void o19(std::vector<P> &v) {
  std::vector<P> keep;
  for (auto &p : v)
    if (!p->names.empty())
      keep.push_back(std::move(p));
  v = std::move(keep);
}
void o20(std::vector<P> &v) {
  P &first = v[0];
  sink(std::move(v[1]));
  first->text = "x";
}
void o21(std::vector<P> &v) {
  Node &first = *v[0];
  sink(std::move(v[1]));
  first.text = "x"; // expected-error {{'first' points into 'v', and 'v[1]' was moved [weavec-safe:stale-borrow]}}
}
