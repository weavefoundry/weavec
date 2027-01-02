// RFC 0043 amendment 233: a function that compares two parameters that may be
// one object.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct {
  uint32_t *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) d;
  size_t n, cap;
} big;
static void grow(big *b, size_t cap) {
  if (cap <= b->cap)
    return;
  uint32_t *d = realloc(b->d, cap * sizeof *d);
  if (!d)
    abort();
  b->d = d;
  b->cap = cap;
}
static uint32_t rec(big *r, const big *a, int k) {
  if (k > 0)
    return rec(r, a, k - 1);
  grow(r, 4);
  return a->n ? a->d[0] : 0;
}
static uint32_t rec2(big *r, const big *a, int k) {
  const uint32_t *p = a->d;
  if (k > 0)
    return rec2(r, a, k - 1);
  grow(r, 4);
  return a->n ? p[0] : 0;
}
static uint32_t odd(big *r, const big *a, int k);
static uint32_t even(big *r, const big *a, int k) {
  if (k > 0)
    return odd(r, a, k - 1);
  grow(r, 4);
  return a->n ? a->d[0] : 0;
}
static uint32_t odd(big *r, const big *a, int k) {
  const uint32_t *p = a->d;
  uint32_t v = k > 0 ? even(r, a, k - 1) : 0;
  return p && a->cap > 0 ? p[0] + v : 0;
}
void t7(big *x, big *y) { rec(x, x, 3); }
// expected-error@+1 {{'x' and 'x' overlap, and 'rec2' may change owners through argument 1 [weavec-safe:call-alias]}}
void t8(big *x, big *y) { rec2(x, x, 3); }
// expected-error@+1 {{'x' and 'x' overlap, and 'even' may change owners through argument 1 [weavec-safe:call-alias]}}
void t9(big *x, big *y) { even(x, x, 3); }
// expected-error@+1 {{'x' and 'x' overlap, and 'odd' may change owners through argument 1 [weavec-safe:call-alias]}}
void t10(big *x, big *y) { odd(x, x, 3); }
