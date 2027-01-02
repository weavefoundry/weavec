// RFC 0058 §4.1, amendment 19: a member of a library owner whose type is
// the program's argument is the program's however the template writes it. A
// `std::optional<T *>` keeps a pointer the program gave it (libc++ writes
// the member `remove_cv_t<value_type>`), which is no owner's link: assigning
// it marks: the block is not reused, and the shadow says that it is dead
// where the optional is read (RFC 0056 amendment 74).
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --check-prefix=IR
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: not --crash %t 2>&1 | FileCheck %s
#include <weavec.h>
#include <cstdio>
#include <memory>
#include <optional>

struct Node {
  long value = 0;
  long pad = 0;
};

struct Cache {
  std::optional<const Node *> last;
};

// IR-LABEL: define {{.*}}void @_Z8remember{{[^(]*}}.weavec.safe(
// IR: store i8 1, ptr
// IR: ret void
__attribute__((noinline)) void remember(Cache &cache, Node *WEAVEC_ESCAPES node) {
  cache.last = std::optional<Node *>(node);
}

__attribute__((noinline)) long value(const Cache &cache) { return (*cache.last)->value; }

struct Owner {
  std::unique_ptr<Node> node;
};

__attribute__((noinline)) void replace(Owner &owner, long value) {
  owner.node.reset();
  owner.node = std::make_unique<Node>();
  owner.node->value = value;
}

// (Not safe code: the rules reject a reference that outlives its object
// where one function shows both.)
WEAVEC_GUARDED int main() {
  Cache cache;
  Owner owner;
  replace(owner, 3);
  remember(cache, owner.node.get());
  remember(cache, owner.node.get()); // (Engaged: the pointer is assigned.)
  replace(owner, 77);
  // CHECK: weavec: heap-use-after-free at {{.*}}refs-optional.cpp:
  // CHECK-NOT: value {{[0-9]}}
  std::printf("value %ld %ld\n", value(cache), owner.node->value);
  return 0;
}
