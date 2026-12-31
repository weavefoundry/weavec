// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// Owners of objects of aliased classes, taken out of an object that changes
// afterwards, and what refers to such objects, stored in the object that has
// them: a B+ tree whose leaves are in a list. (RFC 0068, amendment 12.)
#include <weavec.h>

#include <iterator>
#include <memory>
#include <optional>
#include <utility>
#include <variant>
#include <vector>
struct WEAVEC_ALIASED Leaf {
  std::vector<int> items;
  Leaf *next = nullptr;
};
struct Inner;
struct In2;
using Node = std::variant<std::unique_ptr<Leaf>, std::unique_ptr<Inner>>;
struct Inner {
  std::vector<int> keys;
  std::vector<Node> kids;
};
struct In2 {
  std::vector<std::unique_ptr<Leaf>> kids;
};
struct Cut {
  int key;
  Node right;
};
void a1(In2 &i) {
  auto r = std::make_unique<In2>();
  r->kids.assign(std::make_move_iterator(i.kids.begin() + 1),
                 std::make_move_iterator(i.kids.end()));
  i.kids.erase(i.kids.begin() + 1, i.kids.end());
  // expected-error@+1 {{a borrow of 'r' is stored in 'i.kids.back()->next', which outlives it [weavec-safe:escape]}}
  i.kids.back()->next = r->kids[0].get();
}
Cut a2(Inner &i) {
  auto r = std::make_unique<Inner>();
  r->kids.assign(std::make_move_iterator(i.kids.begin() + 1),
                 std::make_move_iterator(i.kids.end()));
  i.kids.erase(i.kids.begin() + 1, i.kids.end());
  return Cut{1, std::move(r)};
}
Cut a3(Inner &i) {
  auto r = std::make_unique<Inner>();
  r->kids.push_back(std::move(i.kids.back()));
  i.kids.pop_back();
  return Cut{1, std::move(r)};
}
std::unique_ptr<In2> a4(In2 &i) {
  auto r = std::make_unique<In2>();
  r->kids.push_back(std::move(i.kids.back()));
  i.kids.pop_back();
  return r;
}
class T {
  Node root;
  std::optional<Cut> add(Node &n) {
    if (auto *l = std::get_if<0>(&n)) {
      auto r = std::make_unique<Leaf>();
      r->next = (*l)->next;
      (*l)->next = r.get();
      return Cut{1, std::move(r)};
    }
    return add(std::get<1>(n)->kids[0]);
  }
  void t1() {
    if (auto c = add(root)) {
      auto top = std::make_unique<Inner>();
      top->kids.push_back(std::move(root));
      top->kids.push_back(std::move(c->right));
      root = std::move(top);
    }
  }
  void t2() {
    if (auto c = add(root)) {
      root = std::move(c->right);
    }
  }
  void t3() {
    auto top = std::make_unique<Inner>();
    top->kids.push_back(std::move(root));
    root = std::move(top);
  }
};

struct In3 {
  std::vector<std::unique_ptr<Leaf>> kids;
  std::vector<Leaf> flat;
};
int b1(In3 &i) {
  std::vector<Leaf> r = std::move(i.flat);
  Leaf *p = &r[0];
  r.clear();
  // expected-error@+2 {{'p' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  // expected-error@+1 {{'i.flat' is left moved when the function returns [weavec-safe:owner-moved]}}
  return (int)p->items.size();
}
int *b2(In3 &i) {
  int *p = &i.kids[0]->items[0];
  i.kids.clear();
  // expected-error@+1 {{'p' points into 'i.kids', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return p;
}
int b3(In3 &i) {
  auto &v = i.kids[0]->items;
  i.kids.pop_back();
  // expected-error@+1 {{'v' points into 'i.kids', which 'pop_back' may have changed [weavec-safe:stale-borrow]}}
  return v[0];
}
int b4(In3 &i) {
  for (auto &k : i.kids) {
    i.kids.clear();
    // expected-error@+1 {{'k' points into 'i.kids', which 'clear' may have changed [weavec-safe:stale-borrow]}}
    return (int)k->items.size();
  }
  return 0;
}
int b5(In3 &i) {
  auto it = i.kids.begin();
  i.kids.erase(it);
  // expected-error@+1 {{'it' points into 'i.kids', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  return (*it)->items[0];
}
struct Pair {
  std::unique_ptr<Leaf> l;
  Leaf *other = nullptr;
};
int b6(Pair &p) {
  std::unique_ptr<Leaf> &r = p.l;
  p.l.reset();
  p = Pair{};
  return r->items[0];
}
struct Has {
  Leaf own;
  Leaf *at = nullptr;
  std::unique_ptr<Leaf> down;
};
void b8(Has &o) {
  auto r = std::make_unique<Has>();
  // expected-error@+1 {{a borrow of 'r' is stored in 'o.at', which outlives it [weavec-safe:escape]}}
  o.at = &r->own;
}
struct Root {
  struct Holder {
    Root *of = nullptr;
    Leaf *leaf = nullptr;
  } h;
  std::vector<int> v;
  // expected-error@+2 {{'operator=' may change 'this object' through 'Holder{this, nullptr}', which is passed with 'this->h' [weavec-safe:call-alias]}}
  // expected-error@+1 {{'this' is kept by 'this->h', and 'b9' only borrows it [weavec-safe:escape]}}
  void b9() { h = Holder{this, nullptr}; }
  void a1(Leaf *l) { h = Holder{nullptr, l}; }
};
struct Base {
  int n = 0;
};
struct Der : Base {
  struct H {
    Base *b;
  } h;
  // expected-error@+1 {{'this' is kept by 'this->h', and 'b10' only borrows it [weavec-safe:escape]}}
  void b10() { h = H{this}; }
};
struct Mem {
  int n = 0;
  struct H {
    int *p;
  } h;
  // expected-error@+1 {{'this' is kept by 'this->h', and 'b11' only borrows it [weavec-safe:escape]}}
  void b11() { h = H{&n}; }
};
struct VoidH {
  struct H {
    const void *p;
  } h;
  // expected-error@+1 {{'this' is kept by 'this->h', and 'b12' only borrows it [weavec-safe:escape]}}
  void b12() { h = H{this}; }
};
template <class T> struct Box {
  T t;
};
struct Cur {
  std::vector<int> v;
  Box<const std::vector<int> *> h{nullptr};
  // expected-error@+1 {{'this' is kept by 'this->h', and 'b13' only borrows it [weavec-safe:escape]}}
  void b13() { h = Box<const std::vector<int> *>{&v}; }
};
