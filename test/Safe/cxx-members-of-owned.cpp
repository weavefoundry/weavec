// RFC 0053, amendment 133: a change of one member of an object that a pointer
// owns ends no borrow into another member of it, and every borrow that may be
// into the member it changes, by whatever name.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>
struct Lines {
  std::vector<std::string> text;
  void add(const std::string &s) { text.push_back(s); }
};
struct Node {
  Lines lines;
  std::vector<std::string> names;
  std::vector<std::unique_ptr<Node>> kids;
  int count = 0;
  std::map<std::string, int> seen;
};
void u1(std::unique_ptr<Node> &node) {
  for (auto &s : node->names)
    node->lines.add(s);
}
void u2(std::unique_ptr<Node> node) {
  for (auto &s : node->names)
    node->lines.text.push_back(s);
}
void u5(Node &node) {
  for (auto &s : node.names)
    node.seen[s]++;
}
void u6(Node *node) {
  for (auto &s : node->names)
    node->seen[s]++;
}
void u7(std::vector<std::unique_ptr<Node>> &v) {
  for (auto &n : v)
    for (auto &s : n->names)
      n->seen[s]++;
}
void u8(std::vector<std::unique_ptr<Node>> &v) {
  for (auto &s : v[0]->names)
    v[0]->seen[s]++;
}
struct Doc {
  std::unique_ptr<Node> root;
  void u9() {
    for (auto &s : root->names)
      root->seen[s]++;
  }
  void aside() {
    const std::string &s = root->names[0];
    root->count++;
    root->seen.clear();
    root->names.push_back(s);
  }
};
void u13() {
  auto node = std::make_unique<Node>();
  node->names.push_back("x");
  for (auto &s : node->names)
    node->seen[s]++;
}
void w1(std::unique_ptr<Node> &node) {
  for (auto &s : node->names) // expected-error {{the loop over 'node->names' continues after 'push_back' may have changed 'node' [weavec-safe:stale-borrow]}}
    node->names.push_back(s);
}
void w3(std::unique_ptr<Node> &node) {
  std::string &s = node->names[0];
  node.reset();
  s = "x"; // expected-error {{'s' points into 'node', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
void w4(std::unique_ptr<Node> &node) {
  std::string &s = node->names[0];
  *node = Node{};
  s = "x"; // expected-error {{'s' points into 'node', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
void w5(std::unique_ptr<Node> &node) {
  std::string &s = node->names[0];
  Node &n = *node;
  n.names.clear();
  s = "x"; // expected-error {{'s' points into 'node', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void w6(std::unique_ptr<Node> &node) {
  Node &n = *node;
  std::string &s = n.names[0];
  node->names.clear();
  s = "x"; // expected-error {{'s' points into 'node', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void w7(std::unique_ptr<Node> &node) {
  auto &t = node->kids[0]->names;
  node->kids.clear();
  t.clear(); // expected-error {{'t' points into 'node', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void w8(std::unique_ptr<Node> &node) {
  auto &t = node->kids[0]->names;
  auto &u = node->kids[0];
  u->names.clear();
  u.reset();
  t.clear(); // expected-error {{'t' points into 'node', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
struct Link {
  std::string text;
  std::vector<std::string> names;
  std::vector<std::unique_ptr<Link>> kids;
  std::unique_ptr<Link> next;
  Link &self() { return *this; }
  Link &deepest() { return next ? next->deepest() : *this; }
  std::string &textOf() { return text; }
  void drop() { kids.clear(); }
  void cut() { next.reset(); }
};
Link &find(Link &n WEAVEC_LIFETIMEBOUND, const std::string &t);
static Link &last(Link &n WEAVEC_LIFETIMEBOUND) {
  return n.next ? last(*n.next) : n;
}
struct Outer {
  Link in;
  std::optional<Link> maybe;
  std::variant<Link, std::string> one;
  std::pair<Link, Link> two;
  Link arr[2];
  Link &inner() { return in; }
};
struct Base {
  std::vector<std::string> a;
  std::vector<std::string> b;
  Base &base() { return *this; }
  virtual ~Base() = default;
  virtual void change() { a.clear(); }
};
struct Derived : Base {
  std::vector<std::string> c;
  Base member;
  void change() override {
    a.clear();
    b.clear();
    c.clear();
  }
};
std::size_t x1(std::unique_ptr<Link> &n) {
  std::string &s = find(*n, "a").text;
  n->kids.clear();
  return s.size(); // expected-error {{'s' points into 'n', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t x4(std::unique_ptr<Link> &n) {
  std::string &s = last(*n).text;
  n->next.reset();
  return s.size(); // expected-error {{'s' points into 'n', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t x5(std::unique_ptr<Link> &n) {
  std::string &s = n->deepest().text;
  n->next.reset();
  return s.size(); // expected-error {{'s' points into 'n', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t x6(std::unique_ptr<Link> &n) {
  Link *p = n.get();
  while (p->next)
    p = p->next.get();
  std::string &s = p->text;
  n->next.reset();
  return s.size(); // expected-error {{'s' points into 'n', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t x7(std::unique_ptr<Link> &n) {
  Link *p = n.get();
  for (int i = 0; i < 3 && p->next; i++)
    p = p->next.get();
  Link *q = n.get();
  std::string &s = p->text;
  q->cut();
  return s.size(); // expected-error {{'s' points into 'n', which 'cut' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t x8(std::unique_ptr<Link> &n) {
  std::string &s = n->next->text;
  n->cut();
  return s.size(); // expected-error {{'s' points into 'n', which 'cut' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t x9(std::unique_ptr<Link> &n) {
  std::string &s = n->kids[0]->kids[0]->text;
  n->kids[0]->drop();
  return s.size(); // expected-error {{'s' points into 'n', which 'drop' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t x10(std::unique_ptr<Link> &n) {
  std::string &s = n->kids[0]->kids[0]->text;
  n->kids[1]->drop();
  return s.size(); // expected-error {{'s' points into 'n', which 'drop' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t y1(std::unique_ptr<Outer> &o) {
  std::string &s = o->in.next->text;
  o->inner().cut();
  return s.size(); // expected-error {{'s' points into 'o', which 'cut' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t y2(std::unique_ptr<Outer> &o) {
  Link &n = o->in;
  std::string &s = n.next->text;
  o->in.cut();
  return s.size(); // expected-error {{'s' points into 'o', which 'cut' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t y3(std::unique_ptr<Outer> &o) {
  Link &n = o->inner();
  std::string &s = n.next->text;
  o->in.cut();
  return s.size(); // expected-error {{'s' points into 'o', which 'cut' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t y5(std::unique_ptr<Outer> &o) {
  std::string &s = o->maybe->next->text;
  o->maybe.value().cut();
  return s.size(); // expected-error {{'s' points into 'o', which 'cut' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t y7(std::unique_ptr<Outer> &o) {
  std::string &s = o->two.first.next->text;
  std::get<0>(o->two).cut();
  return s.size(); // expected-error {{'s' points into 'o', which 'cut' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t y8(std::unique_ptr<Outer> &o, int i) {
  std::string &s = o->arr[0].next->text;
  o->arr[i].cut();
  return s.size(); // expected-error {{'s' points into 'o', which 'cut' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t z1(std::unique_ptr<Derived> &d) {
  std::string &s = d->a[0];
  static_cast<Base &>(*d).a.clear();
  return s.size(); // expected-error {{'s' points into 'd', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t z2(std::unique_ptr<Derived> &d) {
  std::string &s = d->a[0];
  d->base().a.clear();
  return s.size(); // expected-error {{'s' points into 'd', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t z3(std::unique_ptr<Derived> &d) {
  std::string &s = d->a[0];
  Base &b = *d;
  b.a.clear();
  return s.size(); // expected-error {{'s' points into 'd', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t z4(std::unique_ptr<Base> &d) {
  std::string &s = d->b[0];
  d->change();
  return s.size(); // expected-error {{'s' points into 'd', which 'change' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t z7(std::map<int, Derived> &v) {
  std::string &s = v[0].a[0];
  v.find(0)->second.a.clear();
  return s.size(); // expected-error {{'s' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
