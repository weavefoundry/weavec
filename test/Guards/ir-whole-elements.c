// RFC 0056 amendment 64: the members of one element of an array of structs
// are asked about once: the element is inside the bound, or it is not.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
#include <stddef.h>
#include <stdlib.h>
#include <weavec.h>

struct body {
  double x, y, z, mass;
};

// CHECK-LABEL: define {{.*}}@indexed.weavec.safe
// CHECK: call {{.*}}@llvm.usub.sat.i64(i64 {{.*}}, i64 31)
// CHECK: icmp ult
// CHECK-NOT: icmp ult
// CHECK: ret double
double indexed(const struct body *b, int i) {
  return b[i].x + b[i].y + b[i].z * b[i].mass;
}

// CHECK-LABEL: define {{.*}}@second.weavec.safe
// CHECK: call {{.*}}@llvm.usub.sat.i64(i64 {{.*}}, i64 31)
// CHECK: icmp ult
// CHECK-NOT: icmp u
// CHECK: ret double
double second(const struct body *b) { return b[1].x + b[1].y + b[1].mass; }

// A pointer that walks, with the elements declared.
// CHECK-LABEL: define {{.*}}@walked.weavec.safe
// CHECK: for.body.guarded:
// CHECK: icmp ult
// CHECK-NOT: icmp ult i64
// CHECK: br i1 {{.*}}label %for.body.guarded
double walked(const struct body *WEAVEC_COUNTED_BY(n) b, int n) {
  double s = 0;
  for (const struct body *p = b; p < b + n; p++)
    s += p->x * p->y + p->z;
  return s;
}

// The object at the pointer itself may be shorter than its type: nothing is
// asked of more than the bytes that are read.
struct text {
  int length;
  char bytes[60];
};

// CHECK-LABEL: define {{.*}}@shorter.weavec.safe
// CHECK-NOT: i64 63)
// CHECK: ret i32
int shorter(const struct text *t, int i) { return t->length + t->bytes[i]; }
