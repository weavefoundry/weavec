// RFC 0056 §6: a safe caller passes the bound it holds for a pointer
// argument, and the callee compares with it and asks nothing: a declared
// count narrower than the object stops where the count ends, a local array
// stops at its end, and a pointer handed on stops at the bound its first
// safe function found. A `musttail` call keeps its form (the callee's entry
// is called, which holds nothing), and the callee finds the bound itself.
// RUN: %weavec_cc -O2 %s -o %t.fast
// RUN: %weavec_cc -O2 -fweavec-safe-checks=full %s -o %t.full
// RUN: %weavec_cc -O0 %s -o %t.plain
// RUN: %t.fast narrow 3 | FileCheck %s --check-prefix=OK
// RUN: %t.fast local 3 | FileCheck %s --check-prefix=OK
// RUN: %t.fast tail 7 | FileCheck %s --check-prefix=OK
// RUN: %t.fast through 7 | FileCheck %s --check-prefix=OK
// RUN: %t.plain tail 7 | FileCheck %s --check-prefix=OK
// RUN: not --crash %t.fast narrow 5 2>&1 | FileCheck %s --check-prefix=NARROW
// RUN: not --crash %t.full narrow 5 2>&1 | FileCheck %s --check-prefix=NARROW
// RUN: not --crash %t.plain narrow 5 2>&1 | FileCheck %s --check-prefix=NARROW
// RUN: not --crash %t.fast local 4 2>&1 | FileCheck %s --check-prefix=LOCAL
// RUN: not --crash %t.full local 4 2>&1 | FileCheck %s --check-prefix=LOCAL
// RUN: not --crash %t.plain local 4 2>&1 | FileCheck %s --check-prefix=LOCAL
// RUN: not --crash %t.fast tail 8 2>&1 | FileCheck %s --check-prefix=TAIL
// RUN: not --crash %t.full tail 8 2>&1 | FileCheck %s --check-prefix=TAIL
// RUN: not --crash %t.plain tail 8 2>&1 | FileCheck %s --check-prefix=TAIL
// RUN: not --crash %t.fast through 8 2>&1 | FileCheck %s --check-prefix=THROUGH
// RUN: not --crash %t.full through 8 2>&1 | FileCheck %s --check-prefix=THROUGH
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

// OK: ok
// NARROW: weavec: pointer-out-of-bounds at {{.*}}found-bounds-held.c:[[@LINE+8]]:{{[0-9]+}}: read of 4 bytes at
// NARROW: is 4 bytes after the 16-byte bounds of the pointer at
// LOCAL: weavec: pointer-out-of-bounds at {{.*}}found-bounds-held.c:[[@LINE+6]]:{{[0-9]+}}: read of 4 bytes at
// LOCAL: is 0 bytes after the 16-byte bounds of the pointer at
// LOCAL: is 0 bytes inside 'four' (16 bytes
// THROUGH: weavec: pointer-out-of-bounds at {{.*}}found-bounds-held.c:[[@LINE+3]]:{{[0-9]+}}: read of 4 bytes at
// THROUGH: is 0 bytes after the 32-byte bounds of the pointer at
// THROUGH: weavec: the bounds were found: {{.*}} the 32-byte heap object of type 'int'
WEAVEC_SAFE __attribute__((noinline)) int get(const int *p, size_t i) { return p[i]; }

// The object has eight elements; the caller's declaration says four.
WEAVEC_SAFE __attribute__((noinline)) int narrow(const int *WEAVEC_COUNTED_BY(n) p, size_t n, size_t i) {
  return get(p, i);
}

WEAVEC_SAFE __attribute__((noinline)) int local(size_t i) {
  int four[4] = {1, 2, 3, 4};
  return get(four, i);
}

// TAIL: weavec: pointer-out-of-bounds at {{.*}}found-bounds-held.c:[[@LINE+4]]:{{[0-9]+}}: read of 4 bytes at
// TAIL: is 0 bytes after the 32-byte bounds of the pointer at
WEAVEC_SAFE __attribute__((noinline)) int tail(const int *p, size_t i) {
  if (i > 100)
    return p[i - 100];
  [[clang::musttail]] return tail(p, i + 100);
}

WEAVEC_SAFE __attribute__((noinline)) int through(const int *p, size_t i) { return get(p, i) + 1; }

int main(int argc, char **argv) {
  int *eight = calloc(8, sizeof(int));
  if (!eight || argc < 3)
    return 2;
  size_t i = (size_t)atoi(argv[2]);
  int r = 0;
  if (!strcmp(argv[1], "narrow"))
    r = narrow(eight, 4, i);
  else if (!strcmp(argv[1], "local"))
    r = local(i);
  else if (!strcmp(argv[1], "tail"))
    r = tail(eight, i);
  else if (!strcmp(argv[1], "through"))
    r = through(eight, i);
  printf("ok %d\n", r);
  free(eight);
  return 0;
}
