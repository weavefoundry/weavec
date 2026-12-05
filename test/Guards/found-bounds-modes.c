// RFC 0056 §6, §9: the two modes of `-fweavec-safe-bounds` link together.
// A body's `held` parameter follows from its declaration alone, so a safe
// caller compiled with `declared` passes it to a body compiled with `found`:
// the bound the caller holds (a declared count narrower than the object)
// reaches the callee, which stops where the count ends.
// RUN: rm -rf %t && mkdir -p %t
// RUN: %weavec_cc -O2 -c %s -o %t/callee.o
// RUN: %weavec_cc -O2 -fweavec-safe-bounds=declared -DCALLER -c %s -o %t/caller.o
// RUN: %weavec_cc -O2 %t/callee.o %t/caller.o -o %t/prog
// RUN: %t/prog 3 | FileCheck %s --check-prefix=OK
// RUN: not --crash %t/prog 5 2>&1 | FileCheck %s --check-prefix=NARROW
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE __attribute__((noinline)) int pick(const int *p, size_t i);

#ifndef CALLER
// NARROW: weavec: pointer-out-of-bounds at {{.*}}found-bounds-modes.c:[[@LINE+1]]:{{[0-9]+}}: read of 4 bytes at
WEAVEC_SAFE __attribute__((noinline)) int pick(const int *p, size_t i) { return p[i]; }
#else
WEAVEC_SAFE __attribute__((noinline)) int
narrow(const int *WEAVEC_COUNTED_BY(n) p, size_t n, size_t i) {
  return pick(p, i);
}

// OK: ok 3
int main(int argc, char **argv) {
  int *values = malloc(8 * sizeof(int));
  const size_t i = argc > 1 ? (size_t)atoi(argv[1]) : 0;
  for (int k = 0; k < 8; ++k)
    values[k] = k;
  printf("ok %d\n", narrow(values, 4, i));
  free(values);
  return 0;
}
#endif
