// RFC 0043 amendment 233: two arguments that may be one element, or one
// member.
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
static uint32_t r1(big *r, const big *a, int k) {
  uint32_t v = 0;
  if (k > 0) {
    const uint32_t *p = r->d;
    r1(r, a, k - 1);
// expected-error@+1 {{'p' was taken from 'r' before the call to 'r1', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
    v = p && r->cap ? p[0] : 0;
  }
  grow(r, 4);
  return v;
}
static uint32_t r2(big *r, const big *a, int k) {
  if (k > 0) {
// expected-error@+1 {{'r' and 'r' overlap, and 'r2' may change owners through argument 1 [weavec-safe:call-alias]}}
    r2(r, r, k - 1);
  }
  const uint32_t *p = a->d;
  grow(r, 4);
  return p && r->cap ? p[0] : 0;
}
static uint32_t r3(big *r, const big *a, int k) {
  if (k > 0) {
    r3(r, r, k - 1);
  }
  grow(r, 4);
  return a->n ? a->d[0] : 0;
}
