// RFC 0054, amendment 47: a `void *` is converted to a `bool *` where a `bool` is
// there, as to a struct: no other bytes are read as one.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.plain
// RUN: %t.fast | FileCheck %s
// RUN: %t.plain | FileCheck %s
// RUN: not --crash %t.fast number 2>&1 | FileCheck %s --check-prefix=NUMBER
// RUN: not --crash %t.plain number 2>&1 | FileCheck %s --check-prefix=NUMBER
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

static void *WEAVEC_OWNED cleared(size_t count, size_t size) {
  void *p = calloc(count, size);
  if (!p)
    abort();
  return p;
}

static int order(const void *a, const void *b) {
  return *(const bool *)a - *(const bool *)b;
}

__attribute__((noinline)) static bool *look(void *p) {
  return p; // NUMBER: weavec: bad-cast {{.*}}cast-bool.c:[[@LINE]]:
}

int main(int argc, char **argv) {
  bool *WEAVEC_OWNED WEAVEC_COUNTED_BY(8) flags = cleared(8, 1);
  flags[3] = true;
  qsort(flags, 8, 1, order);
  // CHECK: 1 0
  printf("%d %d\n", flags[7], flags[3]);
  free(flags);
  bool one = argc > 0;
  // CHECK-NEXT: 1
  printf("%d\n", *look(&one));
  int number = 7;
  if (argc > 1)
    printf("%d\n", *look(&number));
  return 0;
}
