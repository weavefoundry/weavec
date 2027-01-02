// A count that bounds two pointers (RFC 0042, amendment 52). Each that is not
// set beside it has to have the new count; those that are may come after it.
// RUN: %weavec_cc -O0 -g -fweavec-safe %s -o %t0 && %t0 | FileCheck %s
// RUN: %weavec_cc -O2 -g -fweavec-safe %s -o %t2 && %t2 | FileCheck %s
// RUN: not --crash %t0 1 2>&1 | FileCheck --check-prefix=HALF %s
// RUN: not --crash %t2 1 2>&1 | FileCheck --check-prefix=HALF %s
// RUN: %weavec_cc -O2 -g -fweavec-safe -fweavec-safe-checks=full %s -o %tf && %tf | FileCheck %s
// RUN: not --crash %tf 1 2>&1 | FileCheck --check-prefix=HALF %s
// CHECK: first
// HALF: weavec: heap-buffer-overflow at {{.*}}count-of-two.c:[[#@LINE+28]]{{(:[0-9]+)?}}: read of 400000 bytes
// HALF-NOT: used
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
typedef struct T {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) keys;
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) values;
  size_t cap;
} T;
// Right: the count first, then both.
static void first(T *t, size_t cap) {
  int *k = calloc(cap, sizeof *k), *v = calloc(cap, sizeof *v);
  if (!k || !v)
    abort();
  free(t->keys);
  free(t->values);
  t->cap = cap;
  t->keys = k;
  t->values = v;
}
// Wrong: one of the two stays small.
static void half(T *t, size_t cap) {
  int *k = calloc(cap, sizeof *k);
  if (!k)
    abort();
  free(t->keys);
  t->keys = k;
  t->cap = cap;
}
static void use(T *t, size_t i) { t->values[i] = 5; }
int main(int argc, char **argv) {
  T t = {0};
  if (argc == 1) {
    first(&t, 4);
    first(&t, 400);
    puts("first");
  } else {
    int *k = calloc(4, sizeof *k), *v = calloc(4, sizeof *v);
    if (!k || !v)
      abort();
    t.keys = k;
    t.values = v;
    t.cap = 4;
    half(&t, 100000);
    puts("half");
    use(&t, 9000);
    puts("used");
  }
  free(t.keys);
  free(t.values);
}
