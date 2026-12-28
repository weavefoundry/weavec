// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 151: a view of pointers ('std::span<Node *const>') is a
// view of the vector that holds them, and a 'std::shared_ptr' that shares the
// block of another points where it was told to, whatever its type shows.
#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <weavec.h>

namespace spans {
struct Plain { int id = 0; };
int f1(std::vector<Plain *> &work, Plain &m) {
  std::span<Plain *const> n = work;
  work.push_back(work[0]);
  return n[0]->id; // expected-error {{'n' points into 'work', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int f2(std::vector<Plain *> &work, Plain &m) {
  std::span<Plain *const> n = work;
  work.push_back(work[0]);
  return n.size(); // expected-error {{'n' points into 'work', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
Plain *f3(std::vector<Plain *> &work, Plain &m) {
  std::span<Plain *> n = work;
  work.push_back(work[0]);
  return n[0]; // expected-error {{'n' points into 'work', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int f4(std::vector<int *> &work) {
  std::span<int *const> n = work;
  work.push_back(work[0]);
  return *n[0]; // expected-error {{'n' points into 'work', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int f5(std::vector<Plain *> &work) {
  auto n = work.begin();
  work.push_back(work[0]);
  return (*n)->id; // expected-error {{'n' points into 'work', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int f6(std::vector<Plain *> &work) {
  std::span<Plain *const> n(work.data(), 1);
  work.push_back(work[0]);
  return n[0]->id; // expected-error {{'n' points into 'work', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int f7(std::vector<Plain *> &work) {
  Plain *const *n = work.data();
  work.push_back(work[0]);
  return (*n)->id; // expected-error {{'n' points into 'work', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int f8(std::vector<Plain *> &work) {
  Plain *const &n = work[0];
  work.push_back(work[0]);
  return n->id; // expected-error {{'n' points into 'work', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int f9(std::vector<std::vector<int>> &work) {
  std::span<const std::vector<int>> n = work;
  work.push_back(work[0]);
  return n[0][0]; // expected-error {{'n' points into 'work', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int g1(std::vector<std::string_view> &work) {
  std::span<const std::string_view> n = work;
  work.push_back(work[0]);
  return n[0][0]; // expected-error {{'n' points into 'work', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int g2() {
  std::vector<Plain *> work;
  std::span<Plain *const> n = work;
  work.push_back(nullptr);
  return n[0]->id; // expected-error {{'n' points into 'work', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int g3(std::vector<Plain *> &work) {
  for (Plain *p : std::span<Plain *const>(work)) // expected-error {{the loop over 'std::span<Plain *const>(work)' continues after 'push_back' may have changed 'work' [weavec-safe:stale-borrow]}}
    work.push_back(p);
  return 0;
}
} // namespace spans

namespace shared {
struct WEAVEC_ALIASED Node { int id = 0; };
struct Tree { std::vector<Node *> order; Node *top = nullptr; };
struct Plain { int id = 0; };
struct PTree { std::vector<Plain *> order; };
void touch(std::vector<Tree> &v);
struct Entry { Tree tree; Tree other; int n = 0; };
std::shared_ptr<Tree> b1(std::vector<Tree> &v) {
  return std::shared_ptr<Tree>(std::make_shared<int>(1), v.data()); // expected-error {{what is returned holds a borrow of 'v', which its type 'std::shared_ptr<Tree>' does not show [weavec-safe:escape]}}
}
std::shared_ptr<Tree> b2(std::vector<Tree> &v) {
  std::shared_ptr<Tree> p(std::make_shared<int>(1), &v[0]);
  return p; // expected-error {{what is returned holds a borrow of 'v', which its type 'std::shared_ptr<Tree>' does not show [weavec-safe:escape]}}
}
std::size_t b3(std::vector<Tree> &v) {
  std::shared_ptr<Tree> p(std::make_shared<int>(1), &v[0]);
  touch(v);
  return p->order.size(); // expected-error {{'p' was taken from 'v' before the call to 'touch', which may change what 'v' owns [weavec-safe:stale-borrow]}}
}
std::size_t b4(std::vector<PTree> &v) {
  std::shared_ptr<PTree> p(std::make_shared<int>(1), &v[0]);
  v.clear();
  return p->order.size(); // expected-error {{'p' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
} // namespace shared

namespace places {
struct Node { int id = 0; };
struct Plain { std::vector<Node *> list; Node *first = nullptr; };
class Other {
public:
  bool ask(int) const;
  bool change(int);
  const std::vector<Node *> &far() const;
  Node *const &one() const;
  Plain *p = nullptr;
};
int b1(const Other &tree) {
  int n = 0;
  for (Node *h : tree.far()) // expected-error {{the loop over 'tree.far()' continues after the call to 'ask', which may reach 'tree' [weavec-safe:stale-borrow]}}
    if (tree.ask(1)) ++n;
  return n;
}
int b2(const Other &tree) {
  Node *const &h = tree.one();
  (void)tree.ask(1);
  return h->id; // expected-error {{'h' points into 'tree', which the call to 'ask' may reach through its object [weavec-safe:stale-borrow]}}
}
Node *&at(std::vector<Node *> &v, int i);
int b3(std::vector<Node *> &v) {
  Node *&n = at(v, 1);
  v.clear();
  return n->id; // expected-error {{'n' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
Node **where(std::vector<Node *> &v, int i);
int b4(std::vector<Node *> &v) {
  Node **n = where(v, 1);
  v.clear();
  return (*n)->id; // expected-error {{'n' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
struct Slot { Node *&at; };
Slot slot(std::vector<Node *> &v);
int b5(std::vector<Node *> &v) {
  Slot n = slot(v);
  v.clear();
  return n.at->id; // expected-error {{'n' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int b6(std::vector<Node *> &v) {
  auto it = std::find(v.begin(), v.end(), nullptr); if (it == v.end()) return 0;
  v.push_back(nullptr);
  return (*it)->id; // expected-error {{'it' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int b7(std::map<int, Node *> &v) {
  Node *&n = v[1];
  v.clear();
  return n->id; // expected-error {{'n' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
class Holder {
public:
  void fill(int);
  Node *const *begin() const;
  std::vector<Node *> v_;
};
int b8(Holder &h) {
  Node *const *n = h.begin();
  h.fill(3);
  return (*n)->id; // expected-error {{'n' points into 'h', which 'fill' may have changed [weavec-safe:stale-borrow]}}
}
void swapIn(Holder &h, Node *&slot);
void b9(Holder &h) {
  swapIn(h, h.v_[0]); // expected-error {{'h.v_[0]' points into 'h', which 'swapIn' may change [weavec-safe:call-alias]}}
}
int g1(Holder &h, Node &n) {
  Node *first = h.v_[0];
  h.fill(1);
  return first->id;
}
void put(Node *&slot);
void g2(Holder &h) { put(h.v_[0]); }
int g3(Holder &h) {
  int n = 0;
  for (Node *each : h.v_) {
    each->id = 1;
    ++n;
  }
  return n;
}
} // namespace places

namespace names {
class WEAVEC_ALIASED Block {
public:
  const std::vector<Block *> &preds() const { return preds_; }
  std::vector<Block *> preds_;
  std::unique_ptr<Block> next_;
  std::string name;
};
struct Plain { std::vector<Block *> list; std::unique_ptr<Plain> next; };
class Tree {
public:
  bool ask(int) const;
  bool change(int);
  const std::vector<Block *> &order() const { return order_; }
  std::vector<Block *> order_;
};
class Other {
public:
  bool ask(int) const;
  const std::vector<Block *> &order() const { return p->list; }
  Plain *p = nullptr;
};
int b1(Tree &tree) {
  int n = 0;
  for (Block *h : tree.order()) // expected-error {{the loop over 'tree.order()' continues after 'change' may have changed 'tree' [weavec-safe:stale-borrow]}}
    if (tree.change(1)) ++n, h->name = "x";
  return n;
}
int b2(const Other &tree) {
  int n = 0;
  for (Block *h : tree.order()) // expected-error {{the loop over 'tree.order()' continues after the call to 'ask', which may reach 'tree' [weavec-safe:stale-borrow]}}
    if (tree.ask(1)) ++n, h->name = "x";
  return n;
}
bool visible(const Block &b) { b.preds_[0]->preds_.clear(); return true; }
int g1(const Tree &tree) {
  int n = 0;
  for (Block *h : tree.order())
    for (Block *p : h->preds())
      if (tree.ask(1)) ++n, p->name = "x";
  return n;
}
struct Seen {
  bool go(int) const { b->preds_.clear(); return true; }
  Block *b = nullptr;
};
char b10(Block *h, Block *p) {
  std::string_view v = h->name;
  p->name = "x";
  return v[0]; // expected-error {{'v' points into what an object of a WEAVEC_ALIASED class owns, which 'operator=' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
int b11(Block *h, Block *p, Block *n) {
  int c = 0;
  for (Block *e : h->preds()) // expected-error {{the loop over 'h->preds()' continues after 'push_back', which may change it through another pointer [weavec-safe:stale-borrow]}}
    p->preds_.push_back(n), ++c, e->name = "x";
  return c;
}
int b12(Block *h, Block *p, Block *n) {
  int c = 0;
  for (Block *e : h->next_->preds()) // expected-error {{the loop over 'h->next_->preds()' continues after 'operator=', which may change it through another pointer [weavec-safe:stale-borrow]}}
    p->next_ = nullptr, ++c, e->name = "x";
  return c;
}
int g2(Block *h, Block *p) {
  int c = 0;
  for (Block *e : h->next_->preds())
    p->name += "x", ++c, e->name = "x";
  return c;
}
void rename(std::string &s);
int g3(Block *h, Block *p) {
  int c = 0;
  for (Block *e : h->next_->preds())
    rename(p->name), ++c, e->name = "x";
  return c;
}
char b14(Block *h, Block *p) {
  std::string &v = h->name;
  char &c = v[0];
  p->name.clear();
  return c; // expected-error {{'c' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
} // namespace names
