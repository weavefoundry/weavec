// RFC 0058 amendment 23: an array of owners is no array of references. Under
// the monitor, blocks released while the array still holds their addresses
// (`for (…) free(a[i]); free(a);`), with sweeps between, report nothing;
// without it no release waits for a sweep.
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-checks=verify %s -o %t
// RUN: env WEAVEC_RT_QUARANTINE=1 %t 2>&1 | FileCheck %s --implicit-check-not=weavec.proven
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-checks=verify %s -o %t0
// RUN: env WEAVEC_RT_QUARANTINE=1 %t0 2>&1 | FileCheck %s --implicit-check-not=weavec.proven
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast
// RUN: env WEAVEC_RT_STATS=1 %t.fast 2>&1 | FileCheck %s --check-prefix=FAST
// CHECK: 77 88
// FAST: 0 typed releases referenced
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct leaf {
  int v;
  char pad[100];
};

struct bag {
  struct leaf *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) items;
  size_t n;
};

static bool fill(struct bag *b, size_t n) {
  struct leaf **items = calloc(n, sizeof *items);
  if (!items)
    return false;
  b->items = items;
  b->n = n;
  for (size_t i = 0; i < n; i++) {
    b->items[i] = malloc(sizeof(struct leaf));
    if (b->items[i])
      b->items[i]->v = (int)i;
  }
  return true;
}

static void drop(struct bag *b) {
  for (size_t i = 0; i < b->n; i++)
    free(b->items[i]);
  free(b->items);
  b->items = NULL;
  b->n = 0;
}

// The same through a local array.
static int local(size_t n) {
  struct leaf *WEAVEC_OWNED *items = calloc(n, sizeof *items);
  if (!items)
    return 0;
  size_t used = 0;
  for (size_t i = 0; i < n; i++) {
    struct leaf *one = malloc(sizeof *one);
    if (!one)
      break;
    one->v = (int)i;
    items[used++] = one;
  }
  const int v = used > 88 ? items[88]->v : 0;
  for (size_t i = 0; i < used; i++)
    free(items[i]);
  free(items);
  return v;
}

int main(void) {
  struct bag b = {0};
  if (!fill(&b, 100000)) {
    drop(&b);
    return 1;
  }
  const int v = b.items[77] ? b.items[77]->v : 0;
  drop(&b);
  printf("%d %d\n", v, local(100000));
  return 0;
}
