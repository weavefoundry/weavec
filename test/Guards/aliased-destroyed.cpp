// RFC 0047, amendment 24: an object of an aliased class that is destroyed in
// memory that stays (an element that `pop_back` takes, what a `std::optional`
// held) is zeroed, so that a pointer another object kept to it finds nothing
// that it still seems to own.
// RUN: %weavec_cxx -std=c++20 -O2 -g -fweavec-safe %s -o %t
// RUN: not --crash %t 1 2>&1 | FileCheck %s
// RUN: not --crash %t 2 2>&1 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -g -fweavec-safe -fweavec-safe-checks=bounds %s -o %t.0
// RUN: not --crash %t.0 1 2>&1 | FileCheck %s
// RUN: not --crash %t.0 2 2>&1 | FileCheck %s
#include <weavec.h>
#include <cstdio>
#include <memory>
#include <optional>
#include <vector>

class WEAVEC_ALIASED Node {
public:
  explicit Node(int value) { data_.assign(4, value); }
  void link(Node &other) { other_ = &other; }
  int linked() const { return other_->data_.at(0); }

private:
  Node *other_ = nullptr;
  std::vector<int> data_;
};

struct Table {
  std::vector<Node> nodes;
  std::optional<Node> last;
};

int main(int count, char **) {
  auto table = std::make_unique<Table>();
  auto node = std::make_unique<Node>(9);
  table->nodes.reserve(4);
  table->nodes.emplace_back(1);
  table->last.emplace(2);
  node->link(count == 2 ? table->nodes.at(0) : *table->last);
  std::printf("linked %d\n", node->linked());
  std::fflush(stdout);
  table->nodes.pop_back();
  table->last.reset();
  const auto other = std::make_unique<std::vector<int>>(4, 7);
  // CHECK: linked {{[12]}}
  // CHECK-NOT: read
  // CHECK: {{out_of_range|library-assertion|null-dereference}}
  std::printf("read %d\n", node->linked());
  return other->at(0);
}
