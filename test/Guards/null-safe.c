// RFC 0051 amendment 19: an access through a null pointer stops a safe
// function in the fast build too, where it has no guard: the page at zero
// faults. LLVM would otherwise read any value where it can tell that the
// pointer is null, and go on.
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=bounds %s -o %t.0
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.2
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: not --crash %t.0 2>&1 | FileCheck %s
// RUN: not --crash %t.0 1 2>&1 | FileCheck %s
// RUN: not --crash %t.2 2>&1 | FileCheck %s
// RUN: not --crash %t.2 1 2>&1 | FileCheck %s
// RUN: not --crash %t.full 2>&1 | FileCheck %s --check-prefix=FULL
// RUN: not --crash %t.full 1 2>&1 | FileCheck %s --check-prefix=LATER
// RUN: %weavec_cc -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --check-prefix=IR
#include <stdio.h>
#include <stdlib.h>

struct node { struct node *next; int value; };

// IR-LABEL: define {{.*}}@main(
// IR-NOT: i32 undef
// IR-NOT: i32 poison
// IR: attributes #{{[0-9]+}} = { {{.*}}null_pointer_is_valid
static struct node *none(void) { return NULL; }

int main(int argc, char **argv) {
  (void)argv;
  // CHECK: weavec: memory-fault at {{.*}}: read at 0x{{0?8?}}{{$}}
  // FULL: weavec: null-dereference at {{.*}}null-safe.c:[[@LINE+2]]:{{[0-9]+}}: read of 4 bytes at 0x8
  if (argc == 1)
    printf("%d\n", none()->value);
  struct node one = {none(), 1};
  // LATER: weavec: null-dereference at {{.*}}null-safe.c:[[@LINE+1]]:{{[0-9]+}}: read of 4 bytes at 0x8
  printf("%d\n", one.next->value);
  return 0;
}
