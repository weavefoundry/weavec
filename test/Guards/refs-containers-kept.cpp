// RFC 0058 amendment 28: what is exempt is what a container keeps for itself.
// A pointer that code which is not safe keeps to an element, or puts back
// after its block was released, marks the block still: it is not reused while
// the pointer is there, and each use below stops.
// UNSUPPORTED: libcxx-before-20
// RUN: %weavec_cxx -std=c++20 -O2 -g -w -fweavec-safe %s -o %t
// RUN: not --crash %t 0 2>&1 | FileCheck %s
// RUN: not --crash %t 1 2>&1 | FileCheck %s
// RUN: not --crash %t 2 2>&1 | FileCheck %s
// RUN: not --crash %t 3 2>&1 | FileCheck %s
// RUN: not --crash %t 4 2>&1 | FileCheck %s
// RUN: not --crash %t 5 2>&1 | FileCheck %s
// RUN: not --crash %t 6 2>&1 | FileCheck %s
// RUN: not --crash %t 7 2>&1 | FileCheck %s
// RUN: not --crash %t 8 2>&1 | FileCheck %s
// CHECK: weavec: heap-use-after-free at {{.*}}: read
#include <weavec.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <queue>
#include <set>
#include <unordered_map>
#include <vector>

struct Node {
  long value = 7;
  long more[5]{};
};
using Owner = std::unique_ptr<Node>;

__attribute__((noinline)) Owner make() { return std::make_unique<Node>(); }
__attribute__((noinline)) void release(Owner &owner) { owner.reset(); }
__attribute__((noinline)) void reuse() {
  for (int i = 0; i < 100; ++i) {
    Owner other = make();
    other->value = 99;
  }
}

__attribute__((noinline)) void show(const Node *node) {
  std::printf("%ld\n", node->value);
}

// The place is cleared, and the block released, before the pointer is back.
WEAVEC_UNSAFE __attribute__((noinline)) void putBack(Node **place, Node **same,
                                                     Owner &owner) {
  Node *was = *place;
  *same = nullptr;
  release(owner);
  *place = was;
}
// The place is another one in each turn of the loop.
WEAVEC_UNSAFE __attribute__((noinline)) void fill(Node **places, int count) {
  Node *first = places[0];
  for (int i = 0; i < count; ++i)
    places[i] = first;
}

WEAVEC_UNSAFE int main(int, char **argv) {
  thread_local Node *kept[4];
  thread_local std::vector<Node *> list;
  Owner owner = make();
  switch (std::atoi(argv[1])) {
  case 0:
    kept[0] = owner.get();
    putBack(&kept[0], &kept[0], owner);
    break;
  case 1:
    kept[0] = owner.get();
    fill(kept, 4);
    kept[0] = nullptr;
    release(owner);
    kept[0] = kept[3];
    break;
  case 2:
    // The program's function that the library calls in a `try` block.
    try {
      const std::vector<int> three(3);
      std::transform(three.begin(), three.end(), std::back_inserter(list),
                     [&](int) WEAVEC_UNSAFE { return owner.get(); });
    } catch (...) {
      return 0;
    }
    release(owner);
    kept[0] = list[1];
    break;
  case 3:
    try {
      list.push_back(owner.get());
      list.push_back(nullptr);
      list.push_back(nullptr);
    } catch (...) {
      return 0;
    }
    release(owner);
    kept[0] = list[0];
    break;
  case 4: {
    std::queue<std::shared_ptr<Node>> queue;
    queue.push(std::make_shared<Node>());
    kept[0] = queue.front().get();
    queue.pop();
    for (int i = 0; i < 80; ++i)
      queue.push(std::make_shared<Node>());
    break;
  }
  case 5: {
    std::unordered_map<int, Node> map;
    map[1].value = 5;
    if (auto found = map.find(1); found != map.end())
      kept[0] = &found->second;
    map.erase(1);
    for (int i = 0; i < 80; ++i)
      map[i + 2];
    break;
  }
  case 6: {
    thread_local std::unordered_map<int, Node>::iterator at;
    std::unordered_map<int, Node> map;
    map[1].value = 5;
    if (auto found = map.find(1); found != map.end())
      at = found;
    map.erase(1);
    for (int i = 0; i < 80; ++i)
      map[i + 2];
    kept[0] = &at->second;
    break;
  }
  case 7: {
    thread_local std::set<int>::iterator at;
    std::set<int> from;
    for (int i = 0; i < 9; ++i)
      from.insert(i);
    std::set<int> copy(from);
    at = copy.begin();
    copy.erase(copy.begin());
    for (int i = 0; i < 60; ++i)
      copy.insert(100 + i);
    std::printf("%d\n", *at);
    return 0;
  }
  case 8: {
    std::vector<std::shared_ptr<Node>> all;
    for (int i = 0; i < 9; ++i)
      all.push_back(std::make_shared<Node>());
    kept[0] = all[2].get();
    all.clear();
    for (int i = 0; i < 9; ++i)
      all.push_back(std::make_shared<Node>());
    break;
  }
  }
  reuse();
  show(kept[0]);
}
