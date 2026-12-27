// The rows of a block of rows are bounded by the block, and an index in a row
// by the row (RFC 0045 amendment 24).
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t
// RUN: %t 2 3 | FileCheck %s --check-prefix=OK
// OK: 5
// RUN: not --crash %t 8 0 2>&1 | FileCheck %s --check-prefix=ROW
// ROW: weavec: pointer-out-of-bounds at {{.*}}rows-allocated.c:[[@LINE+11]]:
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.full
// RUN: %t.full 2 3 | FileCheck %s --check-prefix=OK
// RUN: not --crash %t.full 8 0 2>&1 | FileCheck %s --check-prefix=FULL
// FULL: weavec: {{pointer-out-of-bounds|heap-buffer-overflow}} at {{.*}}rows-allocated.c:[[@LINE+7]]:
#include <stdio.h>
#include <stdlib.h>

enum { Height = 8, Width = 16 };

static int put(int (*rows)[Width], int y, int x, int value) {
  rows[y][x] = value;
  return rows[y][x];
}

int main(int argc, char **argv) {
  if (argc < 3)
    return 1;
  int(*rows)[Width] = calloc(Height, sizeof *rows);
  if (rows == NULL)
    return 1;
  printf("%d\n", put(rows, atoi(argv[1]), atoi(argv[2]), 5));
  free(rows);
  return 0;
}
