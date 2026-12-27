// A member template that calls itself with its own argument is instantiated
// again from the same source after the first instantiation was compiled: what
// the compiler marked in the one is not in the other.
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe %s -o %t0 && %t0 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t2 && %t2 | FileCheck %s
// CHECK: {{^}}6{{$}}
#include <cstdio>
#include <memory>
#include <vector>
#include <weavec.h>
struct Node {
  int value = 0;
  std::vector<std::unique_ptr<Node>> children;
  template <class F> void walk(F &&f) const {
    f(*this);
    for (const auto &child : children)
      child->walk(f);
  }
};
static int sum(const Node &root) {
  int total = 0;
  root.walk([&](const Node &node) { total += node.value; });
  return total;
}
int main() {
  Node root{1, {}};
  root.children.push_back(std::make_unique<Node>(2));
  root.children.push_back(std::make_unique<Node>(3));
  std::printf("%d\n", sum(root));
}
