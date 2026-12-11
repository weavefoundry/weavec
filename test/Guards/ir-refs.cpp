// RFC 0058 §4 in C++: the library's own structure (a std::unique_ptr's
// pointer, a vector's buffer and the moves of its elements) makes no mark;
// an element that is a raw pointer, a member that is one, and a pointer
// kept in a std::atomic do. (A `std::unique_ptr<T>` the structure reaches
// through `std::vector<std::unique_ptr<T>>` before it is complete is an
// owner still: its pointer is a link.) Amendment 15: the owner moving its
// own pointer is no mark: a std::shared_ptr's move assignment (its swap
// stores what its constructor read). (`refs-moves.cpp` pins a vector's
// growth and a hash table's nodes at run time.) Amendment 18: libstdc++'s
// std::unique_ptr keeps its pointer in a std::tuple's member, which is no
// link, so `owns` may mark with it (the residual the amendment records;
// whether it does depends on what the optimizer leaves, so it is not pinned),
// and so does a libc++ before LLVM 20, whose std::unique_ptr keeps its pointer
// in a `__compressed_pair` element.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --allow-unused-prefixes --check-prefixes=CHECK,%if host-darwin && !libcxx-before-20 %{LIBCXX%} %else %{OTHER%}
#include <weavec.h>
#include <atomic>
#include <memory>
#include <vector>

struct Node {
  int v = 0;
};

struct Holder {
  Node *ref = nullptr; // a reference
};

// CHECK-LABEL: define {{.*}}void @_Z4owns{{[^(]*}}(
// LIBCXX-NOT: store i8 1,
// CHECK: ret void
__attribute__((noinline)) void owns(std::vector<std::unique_ptr<Node>> &nodes) {
  nodes.push_back(std::make_unique<Node>());
}

// CHECK-LABEL: define {{.*}}void @_Z6refers{{[^(]*}}.weavec.safe(
// CHECK: store i8 1,
// CHECK: ret void
__attribute__((noinline)) void refers(std::vector<Node *> &nodes, Node *WEAVEC_ESCAPES node) {
  nodes.push_back(node);
}

// CHECK-LABEL: define {{.*}}void @_Z4keep{{[^(]*}}(
// CHECK: store i8 1,
// CHECK: ret void
__attribute__((noinline)) void keep(Holder &holder, Node &WEAVEC_ESCAPES node) {
  holder.ref = &node;
}

// CHECK-LABEL: define {{.*}}void @_Z7publish{{[^(]*}}.weavec.safe(
// CHECK: store i8 1,
// CHECK: ret void
__attribute__((noinline)) void publish(std::atomic<Node *> &slot, Node *WEAVEC_ESCAPES node) {
  slot.store(node);
}

struct Slot {
  std::shared_ptr<Node> node;
};

// CHECK-LABEL: define {{.*}}void @_Z6assign{{[^(]*}}(
// CHECK-NOT: store i8 1,
// CHECK: ret void
__attribute__((noinline)) void assign(Slot &slot, std::shared_ptr<Node> node) {
  slot.node = std::move(node);
}

