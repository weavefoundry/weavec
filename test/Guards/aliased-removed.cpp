// RFC 0068 §1: a pointer to an object of an aliased class may be in a register
// or on the stack while the object is released: its block waits for a sweep,
// and the pointer reads that block, zeroed, never another object.
// RUN: %weavec_cxx -std=c++20 -O2 -g -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -g -fweavec-safe -fweavec-safe-checks=bounds %s -o %t.0
// RUN: %t.0 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -g -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: not --crash %t.full 2>&1 | FileCheck %s --check-prefix=FULL
#include <weavec.h>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class WEAVEC_ALIASED Node {
public:
  explicit Node(int id) : id_(id) {}
  int id() const { return id_; }
  // (The pointer that it returns is to what the list owns now.)
  Node *add(std::unique_ptr<Node> child) {
    Node *raw = child.get();
    children_.push_back(std::move(child));
    return raw;
  }
  void remove(const Node &child) {
    std::erase_if(children_, [&](const std::unique_ptr<Node> &each) {
      return each.get() == &child;
    });
  }

private:
  int id_;
  std::vector<std::unique_ptr<Node>> children_;
};

int main() {
  auto root = std::make_unique<Node>(1);
  Node *child = root->add(std::make_unique<Node>(2));
  // CHECK: child 2
  std::printf("child %d\n", child->id());
  std::fflush(stdout);
  root->remove(*child);
  const auto other = std::make_unique<Node>(3);
  // CHECK: child 0, other 3, one 0
  // FULL: heap-use-after-free at {{.*}}aliased-removed.cpp
  std::printf("child %d, other %d, one %d\n", child->id(), other->id(),
              static_cast<int>(child == other.get()));
}
