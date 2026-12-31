// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// A pointer to what a local std::unique_ptr owns, stored before the owner is
// moved where it stays: the pointer is a reference, and its block goes on.
// (RFC 0053, amendment 262.)
#include <weavec.h>

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
struct Leaf {
  std::vector<int> items;
  Leaf *next = nullptr;
  Leaf *prev = nullptr;
  std::unique_ptr<Leaf> down;
};
struct Split {
  int key;
  std::unique_ptr<Leaf> right;
};
std::unique_ptr<Leaf> a1(Leaf &a) {
  auto r = std::make_unique<Leaf>();
  a.next = r.get();
  return r;
}
Split a2(Leaf &a) {
  auto r = std::make_unique<Leaf>();
  r->next = a.next;
  a.next = r.get();
  return Split{1, std::move(r)};
}
void a3(Leaf &a) {
  auto r = std::make_unique<Leaf>();
  a.next = r.get();
  a.down = std::move(r);
}
void a4(Leaf &a, bool c) {
  auto r = std::make_unique<Leaf>();
  if (c)
    a.next = r.get();
  a.down = std::move(r);
}
struct Reg {
  std::vector<std::unique_ptr<Leaf>> all;
  std::vector<Leaf *> named;
  std::map<std::string, Leaf *> by;
  Leaf *last = nullptr;
  void add(const std::string &n) {
    auto r = std::make_unique<Leaf>();
    named.push_back(r.get());
    by[n] = r.get();
    by.emplace(n + "x", r.get());
    last = r.get();
    all.push_back(std::move(r));
  }
  void b1() {
    auto r = std::make_unique<Leaf>();
    // expected-error@+1 {{a borrow of 'r' is stored in 'this->named', which outlives it [weavec-safe:escape]}}
    named.push_back(r.get());
  }
  void b2() {
    auto r = std::make_unique<Leaf>();
    // expected-error@+1 {{a borrow of 'r' is stored in 'this->last', which outlives it [weavec-safe:escape]}}
    last = r.get();
  }
  void b3(bool c) {
    auto r = std::make_unique<Leaf>();
    // expected-error@+1 {{a borrow of 'r' is stored in 'this->last', which outlives it [weavec-safe:escape]}}
    last = r.get();
    if (c)
      all.push_back(std::move(r));
  }
  void b4() {
    auto r = std::make_unique<Leaf>();
    all.push_back(std::move(r));
    // expected-error@+2 {{'r' is used after it was moved [weavec-safe:owner-moved]}}
    // expected-error@+1 {{a borrow of 'r' is stored in 'this->last', which outlives it [weavec-safe:escape]}}
    last = r.get();
  }
  void b5() {
    Leaf r;
    // expected-error@+1 {{a borrow of 'r' is stored in 'this->last', which outlives it [weavec-safe:escape]}}
    last = &r;
    Leaf t = std::move(r);
    (void)t;
  }
  int b6() {
    auto r = std::make_unique<Leaf>();
    last = r.get();
    Leaf *p = r.get();
    all.push_back(std::move(r));
    all.clear();
    // expected-error@+1 {{'p' points into 'all', which 'clear' may have changed [weavec-safe:stale-borrow]}}
    return (int)p->items.size();
  }
  Leaf *a5() {
    auto r = std::make_unique<Leaf>();
    last = r.get();
    Leaf *p = r.get();
    all.push_back(std::move(r));
    return p;
  }
};
struct Keep {
  int *at = nullptr;
  const std::string *s = nullptr;
};
void b7(Keep &k) {
  auto r = std::make_unique<Leaf>();
  r->items.push_back(1);
  // expected-error@+1 {{a borrow of 'r' is stored in 'k.at', which outlives it [weavec-safe:escape]}}
  k.at = &r->items[0];
  auto t = std::move(r);
  (void)t;
}
