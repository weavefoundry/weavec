// RFC 0058 amendment 15: the library moving an owner's own pointer makes no
// mark, so the blocks it releases go back to their pools: a vector's
// buffer as it grows (moved to its split buffer and back), a hash table's
// nodes (each from its holder into a bucket), a std::shared_ptr's object
// through move assignments. No typed release is referenced. Amendment 18:
// so with libstdc++, whose classes of `std` are `St<name>` and whose hash
// table rehashes each node of its chain into the buckets it allocated. (Not pinned:
// the two patterns the amendment lists as marking still.)
// UNSUPPORTED: libcxx-before-20
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: env WEAVEC_RT_STATS=1 %t 2>&1 | FileCheck %s
// CHECK: sum 4950 2450 99
// CHECK: weavec: runtime: {{[1-9][0-9]*}} releases to a pool
// CHECK: weavec: runtime: 0 typed releases referenced (to the quarantine)
// CHECK-NOT: referenced releases of
#include <weavec.h>
#include <cstdio>
#include <memory>
#include <unordered_map>
#include <vector>

struct Node {
  long v = 0;
  long w = 0;
};

__attribute__((noinline)) std::shared_ptr<Node> make(long v) {
  auto made = std::make_shared<Node>();
  made->v = v;
  return made;
}

__attribute__((noinline)) void put(std::unordered_map<long, Node> &names,
                                   long key) {
  names[key].v = key;
}

int main() {
  long grown = 0;
  long named = 0;
  long last = 0;
  for (int round = 0; round < 50; ++round) {
    std::vector<Node> nodes;
    std::unordered_map<long, Node> names;
    std::shared_ptr<Node> slot;
    for (long i = 0; i < 100; ++i) {
      nodes.push_back(Node{i, 0});
      if (i % 2 == 0)
        put(names, i);
      slot = make(i);
    }
    grown = 0;
    for (const Node &node : nodes)
      grown += node.v;
    named = 0;
    for (const auto &[key, node] : names)
      named += node.v;
    last = slot->v;
  }
  std::printf("sum %ld %ld %ld\n", grown, named, last);
  std::fflush(stdout); // (Before the runtime's statistics.)
}
