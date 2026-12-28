// The bytes between a small member of a union and its end are zero, and no
// memory: a value made in a local and stored through one of many pointers (an
// interpreter's stack) stores zeros.
//
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -S -emit-llvm %s -o - \
// RUN:   | FileCheck %s
#include <stdbool.h>
#include <weavec.h>

enum kind { Nil, Bool, Number };
struct value {
  enum kind kind;
  union {
    bool boolean WEAVEC_WHEN(Bool);
    double number WEAVEC_WHEN(Number);
  } as WEAVEC_TAGGED_BY(kind);
};

// CHECK-LABEL: define{{.*}} @run.weavec.safe(
// CHECK-NOT: alloca [7 x i8]
// CHECK: llvm.memset.p0.i64(ptr {{.*}}, i8 0, i64 7,
// CHECK-LABEL: define{{.*}} @run(
int run(const unsigned char *WEAVEC_COUNTED_BY(n) code, int n,
        struct value *WEAVEC_COUNTED_BY(64) stack) {
  struct value *sp = stack;
  for (int i = 0; i < n; i++) {
    switch (code[i]) {
    case 0:
      *sp++ = (struct value){.kind = Number, .as.number = i};
      break;
    case 1:
      sp--;
      break;
    case 2:
      if (sp[-1].kind == Number && sp[-2].kind == Number) {
        bool less = sp[-2].as.number < sp[-1].as.number;
        sp--;
        sp[-1] = (struct value){.kind = Bool, .as.boolean = less};
      }
      break;
    case 3:
      if (sp[-1].kind == Bool && sp[-1].as.boolean)
        return i;
      break;
    default:
      sp[-1] = sp[-2];
      break;
    }
  }
  return n;
}
