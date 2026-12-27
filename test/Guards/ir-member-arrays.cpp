// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-checks=verify -S -emit-llvm %s -o - | FileCheck --check-prefix=VERIFY %s

// RFC 0048, amendment 27: in a fast C++ unit an element of an array that is a
// member of an object the function was given or loaded has no guard: Clang's
// check of the subscript keeps it in the array, and the array is in the object.

#include <weavec.h>

struct Plain {
  int rows[4] = {};
};
class Holder {
public:
  explicit Holder(const Plain &plain) : plain_(plain) {}
  int constant() const;
  int variable(unsigned i) const;
  double nested(int i, int j) const;

private:
  const Plain &plain_;
  double matrix_[4][8] = {};
};

// CHECK-LABEL: define {{.*}} @_ZNK6Holder8constantEv(
// CHECK-NOT: weavec
// CHECK: ret i32
int Holder::constant() const { return plain_.rows[1]; }

// The index is compared, and nothing else.
// CHECK-LABEL: define {{.*}} @_ZNK6Holder8variableEj(
// CHECK-NOT: weavec
// CHECK: icmp ult i32 %i, 4
// CHECK-NOT: weavec
// CHECK: ret i32
// VERIFY-LABEL: define {{.*}} @_ZNK6Holder8variableEj(
// VERIFY: call {{.*}}@__weavec_rt_
// VERIFY: ret i32
int Holder::variable(unsigned i) const { return plain_.rows[i]; }

// CHECK-LABEL: define {{.*}} @_ZNK6Holder6nestedEii(
// CHECK-NOT: weavec
// CHECK: icmp ult i32 %i, 4
// CHECK-NOT: weavec
// CHECK: icmp ult i32 %j, 8
// CHECK-NOT: weavec
// CHECK: ret double
double Holder::nested(int i, int j) const { return matrix_[i][j]; }

// In an object of more than a page, that the object is not null is asked.
struct Large {
  int cells[4096] = {};
};
// CHECK-LABEL: define {{.*}} @_Z5largeRK5Largej(
// CHECK: icmp ult i32 %i, 4096
// CHECK: icmp eq ptr %large, null
// CHECK: ret i32
int large(const Large &large, unsigned i) { return large.cells[i]; }

// A pointer that the function made is guarded as before.
// CHECK-LABEL: define {{.*}} @_Z8computedPK5Plainjj{{.*}}(
// CHECK: __weavec_rt_
// CHECK: ret i32
int computed(const Plain *WEAVEC_COUNTED_BY(count) plains, unsigned count, unsigned i) { return plains[i].rows[i]; }
