// RFC 0042 amendment 37: a loop whose comparisons do not all hold runs with
// them, and stops at the access that fails, after what came before it.
// RUN: %weavec_cc -std=gnu17 -g -O2 -fweavec-safe %s -o %t
// RUN: %t all | FileCheck %s --check-prefix=ALL
// RUN: not --crash %t past 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: not --crash %t below 2>&1 | FileCheck %s --check-prefix=BELOW
// RUN: not --crash %t wraps 2>&1 | FileCheck %s --check-prefix=WRAPS
// RUN: not --crash %t endless 2>&1 | FileCheck %s --check-prefix=ENDLESS
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

enum { Count = 100 };

__attribute__((noinline)) static void fill(int *WEAVEC_COUNTED_BY(m) a, int m,
                                           int n, int *last) {
  for (int i = 0; i < n; i++) {
    a[i] = i; // PAST: weavec: pointer-out-of-bounds at {{.*}}.c:[[#@LINE]]:
    *last = i;
  }
}

__attribute__((noinline)) static long down(const int *WEAVEC_COUNTED_BY(m) a,
                                           int m, int from, int to) {
  long s = 0;
  for (int i = from; i >= to; i--)
    s += a[i]; // BELOW: weavec: pointer-out-of-bounds at {{.*}}.c:[[#@LINE]]:
  return s;
}

// (16 times 1 << 28 is 1 << 32: the index comes back to 0.)
__attribute__((noinline)) static long column(const int *WEAVEC_COUNTED_BY(m) a,
                                             int m, int width, int n) {
  long s = 0;
  for (int i = 0; i < n; i++)
    s += a[i * width]; // WRAPS: weavec: pointer-out-of-bounds at {{.*}}.c:[[#@LINE]]:
  return s;
}

__attribute__((noinline)) static long upTo(const int *WEAVEC_COUNTED_BY(m) a,
                                           int m, int from, int n) {
  long s = 0;
  for (int i = from; i <= n; i++)
    s += a[i]; // ENDLESS: weavec: pointer-out-of-bounds at {{.*}}.c:[[#@LINE]]:
  return s;
}

int main(int argc, char **argv) {
  const char *what = argc > 1 ? argv[1] : "all";
  int *a = malloc(Count * sizeof *a);
  int last = -1;
  if (a == NULL)
    abort();
  fill(a, Count, Count, &last);
  // ALL: 99 4950 4950 0 4950 0
  printf("%d %ld %ld %ld %ld %ld\n", last, down(a, Count, Count - 1, 0),
         column(a, Count, 1, Count), column(a, Count, INT_MIN, 0),
         upTo(a, Count, 0, Count - 1), upTo(a, Count, 5, INT_MIN));
  fflush(stdout);
  if (strcmp(what, "past") == 0)
    fill(a, Count, Count + 1, &last);
  if (strcmp(what, "below") == 0)
    last = (int)down(a, Count, Count - 1, -1);
  if (strcmp(what, "wraps") == 0)
    last = (int)column(a, Count, 1 << 28, 64);
  if (strcmp(what, "endless") == 0)
    last = (int)upTo(a, Count, 0, INT_MAX);
  printf("%d\n", last);
  free(a);
  return 0;
}
