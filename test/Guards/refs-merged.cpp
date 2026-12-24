// RFC 0058 amendment 19 in C++, where every access of the program has a
// scope of the domain `weavec.refs`, so that a merged access keeps the
// facts of each: a load of a reference member merged with a load through a
// `T *const &`, which may be of anything, is no copied reference, and the
// store of what it loaded marks. Two references' loads merged make none.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
#include <weavec.h>

struct Node {
  long value = 0;
};

struct Holder {
  Node *ref = nullptr; // a reference
};

// CHECK-LABEL: define {{.*}}void @_Z6choose{{[^(]*}}(
// CHECK: store i8 1, ptr
// CHECK: ret void
__attribute__((noinline)) void choose(Holder &holder, const Holder &WEAVEC_ESCAPES a,
                                      Node *const &WEAVEC_ESCAPES b, bool other) {
  if (other)
    holder.ref = a.ref;
  else
    holder.ref = b;
}

// CHECK-LABEL: define {{.*}}void @_Z4copy{{[^(]*}}(
// CHECK-NOT: store i8 1, ptr
// CHECK: ret void
__attribute__((noinline)) void copy(Holder &holder, const Holder &WEAVEC_ESCAPES a,
                                    const Holder &WEAVEC_ESCAPES b, bool other) {
  if (other)
    holder.ref = a.ref;
  else
    holder.ref = b.ref;
}
