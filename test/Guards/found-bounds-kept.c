// RFC 0056 amendment 51: a function keeps the last bound it was told of each
// declaration, and asks again once a block may have ended: after its own
// releases, after a call that released, and for a pointer that is not in the
// run it was told of.
// RUN: %weavec_cc -O2 -fweavec-safe %s %S/Inputs/found-bounds-kept-other.c -o %t
// RUN: %t && env WEAVEC_RT_STATS=1 %t 2>&1 | FileCheck %s --check-prefix=COUNT
// RUN: not --crash %t shrunk 2>&1 | FileCheck %s --check-prefix=SHRUNK
// RUN: not --crash %t smaller 2>&1 | FileCheck %s --check-prefix=SMALLER
// RUN: not --crash %t past 2>&1 | FileCheck %s --check-prefix=PAST
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
#include "Inputs/found-bounds-kept.h"

// The other file's function releases nothing, or something: one question, and
// one more after each release.
// COUNT: weavec: runtime: 11 bounds found at {{.*}}found-bounds-kept.c:[[#@LINE+5]]:{{.*}} (sum, 'b->items')
__attribute__((noinline)) static long sum(const struct buffer *b, int each) {
  long total = 0;
  for (int i = 0; i < 1000; i++) {
    look(b, i, each);
    total += b->items[i % b->count];
  }
  return total;
}

__attribute__((noinline)) static int after(struct buffer *b, int i, int how) {
  int found = 0;
  for (int turn = 0; turn < 2; turn++) {
    // SHRUNK: weavec: pointer-out-of-bounds at {{.*}}found-bounds-kept.c:[[#@LINE+2]]:
    // SMALLER: weavec: pointer-out-of-bounds at {{.*}}found-bounds-kept.c:[[#@LINE+1]]:
    found += b->items[i];
    change(b, how);
  }
  return found;
}

// A pointer to another array is not in the run of the last.
__attribute__((noinline)) static int both(const int *WEAVEC_ESCAPES first,
                                          const int *WEAVEC_ESCAPES second,
                                          int i) {
  const int *each[2] = {first, second};
  int found = 0;
  for (int turn = 0; turn < 2; turn++)
    // PAST: weavec: pointer-out-of-bounds at {{.*}}found-bounds-kept.c:[[#@LINE+1]]:
    found += each[turn][i];
  return found;
}

int main(int argc, char **argv) {
  struct buffer b = {.items = calloc(8, sizeof(int)), .count = 8};
  if (b.items == NULL)
    return 1;
  for (int i = 0; i < 8; i++)
    b.items[i] = i;
  const char *mode = argc > 1 ? argv[1] : "";
  int status = 0;
  if (strcmp(mode, "shrunk") == 0) {
    printf("%d\n", after(&b, 7, SHRINK));
  } else if (strcmp(mode, "smaller") == 0) {
    printf("%d\n", after(&b, 7, REPLACE));
  } else if (strcmp(mode, "past") == 0) {
    int *four = calloc(4, sizeof(int));
    if (four != NULL)
      printf("%d\n", both(b.items, four, 5));
    free(four);
  } else if (sum(&b, 0) != 3500 || sum(&b, 100) != 3500) {
    status = 2;
  }
  free(b.items);
  return status;
}
