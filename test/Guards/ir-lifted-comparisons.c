// RFC 0042 amendment 37: a loop whose comparisons all hold if they do in its
// first and its last iteration has a version without them, which is chosen
// before it starts and may be vectorized; the other keeps them.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -fweavec-checks=verify -S -emit-llvm %s -o - | FileCheck %s --check-prefix=VERIFY
#include <weavec.h>

// VERIFY-NOT: weavec.compares

// CHECK-LABEL: define {{.*}}@counted.weavec.safe
// CHECK: weavec.compares:
// CHECK: vector.body:
// CHECK-NOT: icmp ult
// CHECK: br i1 {{.*}}label %vector.body
long counted(const int *WEAVEC_COUNTED_BY(m) a, int m, int n) {
  long s = 0;
  for (int i = 0; i < n; i++)
    s += a[i];
  return s;
}

// A found bound, and `<=`, which could go on for ever.
// CHECK-LABEL: define {{.*}}@found.weavec.safe
// CHECK: weavec.compares:
// CHECK: vector.body:
long found(const int *a, int n) {
  long s = 0;
  for (int i = 1; i <= n; i++)
    s += a[i];
  return s;
}

// An index that may wrap, for which the loop asks too.
// CHECK-LABEL: define {{.*}}@column.weavec.safe
// CHECK: weavec.compares:
// CHECK: call {{.*}}@llvm.sadd.with.overflow
// CHECK: @__weavec_rt_bounds_fail
double column(const double *WEAVEC_COUNTED_BY(m) a, int m, int width, int j,
              int n) {
  double s = 0;
  for (int i = 0; i < n; i++)
    s += a[i * width + j];
  return s;
}

// Two pointers, one down and one up.
// CHECK-LABEL: define {{.*}}@product.weavec.safe
// CHECK: weavec.compares:
long product(const char *a, const char *b, int n) {
  const char *p = a + n - 1, *q = b, *end = b + n - 1;
  long s = 0;
  while (p >= a && q <= end)
    s += *p-- * *q++;
  return s;
}

// What does not move by one step keeps its comparison.
// CHECK-LABEL: define {{.*}}@squares.weavec.safe
// CHECK-NOT: weavec.compares:
// CHECK: ret i64
long squares(const int *WEAVEC_COUNTED_BY(m) a, int m, int n) {
  long s = 0;
  for (int i = 0; i < n; i++)
    s += a[i * i];
  return s;
}
