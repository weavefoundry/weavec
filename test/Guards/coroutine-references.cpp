// RFC 0073 §3, §9: a reference to an object of a WEAVEC_ALIASED class that a
// coroutine holds across a suspension names its own object, zeroed once that
// is released, and never another. A checked build stops at the use.
// RUN: %weavec_cxx -std=c++20 -g -O2 -fweavec-safe %s -o %t.s2 && %t.s2 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -g -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.f2
// RUN: not --crash %t.f2 2>&1 | FileCheck %s --check-prefix=CHECKED
// CHECK: held 0
// CHECK: held 0
// CHECKED: weavec: heap-use-after-free at {{.*}}coroutine-references.cpp:
#include <weavec.h>
#include <weavec/task.h>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>
struct WEAVEC_ALIASED Node { int id = 0; std::string name; std::vector<std::unique_ptr<Node>> kids; };
struct Tree { std::vector<std::unique_ptr<Node>> nodes; };
weavec::task<int> holds(Node &n) {
  co_await weavec::yield();
  co_await weavec::yield();
  co_return n.id * 1000 + static_cast<int>(n.name.size());
}
weavec::task<int> holdsLocal(Tree &t) {
  Node &n = *t.nodes.at(0);
  Node *p = t.nodes.at(1).get();
  co_await weavec::yield();
  co_await weavec::yield();
  co_return n.id * 1000 + p->id;
}
weavec::task<void> changes(Tree &t) {
  t.nodes.clear();
  for (int i = 0; i < 64; ++i) {
    auto n = std::make_unique<Node>();
    n->id = 7;
    n->name = "other";
    t.nodes.push_back(std::move(n));
  }
  co_return;
}
void fill(Tree &t) {
  t.nodes.clear();
  for (int i = 1; i < 4; ++i) {
    auto n = std::make_unique<Node>();
    n->id = i;
    n->name = "mine";
    t.nodes.push_back(std::move(n));
  }
}
weavec::task<int> both(Tree &t, int which) {
  weavec::scope s;
  s.spawn(changes(t));
  int r = 0;
  if (which == 0) r = co_await holds(*t.nodes.at(0));
  else r = co_await holdsLocal(t);
  co_return r;
}
int main() {
  Tree t;
  for (int w = 0; w < 2; ++w) {
    fill(t);
    std::printf("held %d\n", weavec::run(both(t, w)));
  }
}
