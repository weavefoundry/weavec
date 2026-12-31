// RFC 0043, amendment 291: what a function of the file writes, and an element
// whose block a local borrows across a call of it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct Q {
  struct Q *WEAVEC_OWNED kid[2];
  struct Q * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n, cap, i;
} Q;
static void drop(Q *WEAVEC_OWNED q) {
  if (!q)
    return;
  drop(q->kid[0]);
  q->kid[0] = NULL;
  drop(q->kid[1]);
  q->kid[1] = NULL;
  for (int i = 0; i < q->n; i++) {
    drop(q->at[i]);
    q->at[i] = NULL;
  }
  free(q->at);
  free(q);
}
static void c0(Q *q, int by) { q->n += by; }
static void c1(Q *q, int by) {
  Q *t = q->kid[0];
  q->kid[0] = q->kid[1];
  q->kid[1] = t;
  q->n += by;
}
static void c2(Q *q, int by) {
  Q *WEAVEC_OWNED *k = q->kid;
  Q *t = k[0];
  k[0] = k[1];
  k[1] = t;
  q->n += by;
}
static void c3(Q *q, int by) {
  Q *WEAVEC_OWNED *k = &q->kid[0];
  Q *t = k[0];
  k[0] = k[1];
  k[1] = t;
  q->n += by;
}
static void c4(Q *q, int by) { c1(q, by); }
static void c5(Q *q, int by) {
  Q *WEAVEC_OWNED *k = &q->kid[1];
  Q *t = *k;
  *k = q->kid[0];
  q->kid[0] = t;
  q->n += by;
}
static void c6(Q *q, int by) { q->i += by; }
static void c7(int *n, int by) { *n += by; }
static void c8(Q *q, int by) {
  if (by > 1) {
    memmove(&q->at[0], &q->at[1], sizeof *q->at);
  }
}
void c9(Q *q, int by);
static void a0(Q *q) {
  Q *kid = q->kid[0];
  c0(q, kid->n);
  drop(kid);
  q->kid[0] = NULL;
}
static void a1(Q *q) {
  Q *kid = q->kid[0];
  c1(q, kid->n);
// expected-error@+1 {{'kid' is given up while 'q->kid[0]' still owns its block [weavec-safe:owner-moved]}}
  drop(kid);
  q->kid[0] = NULL;
}
static void a2(Q *q) {
  Q *kid = q->kid[0];
  c2(q, kid->n);
// expected-error@+1 {{'kid' is given up while 'q->kid[0]' still owns its block [weavec-safe:owner-moved]}}
  drop(kid);
  q->kid[0] = NULL;
}
static void a3(Q *q) {
  Q *kid = q->kid[0];
  c3(q, kid->n);
// expected-error@+1 {{'kid' is given up while 'q->kid[0]' still owns its block [weavec-safe:owner-moved]}}
  drop(kid);
  q->kid[0] = NULL;
}
static void a4(Q *q) {
  Q *kid = q->kid[0];
  c4(q, kid->n);
// expected-error@+1 {{'kid' is given up while 'q->kid[0]' still owns its block [weavec-safe:owner-moved]}}
  drop(kid);
  q->kid[0] = NULL;
}
static void a5(Q *q) {
  Q *kid = q->kid[0];
  c5(q, kid->n);
// expected-error@+1 {{'kid' is given up while 'q->kid[0]' still owns its block [weavec-safe:owner-moved]}}
  drop(kid);
  q->kid[0] = NULL;
}
static void a6(Q *q) {
// expected-error@+1 {{'q->kid[q->i & 1]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  Q *kid = q->kid[q->i & 1];
  c6(q, kid->n);
  drop(kid);
  q->kid[q->i & 1] = NULL;
}
static void a7(Q *q) {
// expected-error@+1 {{'q->kid[q->i & 1]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  Q *kid = q->kid[q->i & 1];
  c0(q, kid->n);
  drop(kid);
  q->kid[q->i & 1] = NULL;
}
static void a8(Q *q) {
// expected-error@+1 {{'q->kid[q->i & 1]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  Q *kid = q->kid[q->i & 1];
  c7(&q->i, kid->n);
  drop(kid);
  q->kid[q->i & 1] = NULL;
}
static void a9(Q *q) {
  if (q->n < 2)
    return;
  Q *kid = q->at[0];
  c8(q, kid->n);
// expected-error@+1 {{'kid' is given up while 'q->at[0]' still owns its block [weavec-safe:owner-moved]}}
  drop(kid);
  q->at[0] = NULL;
}
static void aa(Q *q) {
  if (q->n < 2)
    return;
  Q *kid = q->at[0];
  c9(q, kid->n);
// expected-error@+2 {{'kid' was taken from 'q' before the call to 'c9', which may release or replace what 'q' owns [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'kid' is given up while 'q->at[0]' still owns its block [weavec-safe:owner-moved]}}
  drop(kid);
  q->at[0] = NULL;
}
static void ab(Q *q) {
  if (q->n < 2)
    return;
  Q *kid = q->at[0];
  c6(q, kid->n);
  drop(kid);
  q->at[0] = NULL;
}
static void ac(Q *q, int i) {
  if (q->n < 2)
    return;
// expected-error@+1 {{'q->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  Q *kid = q->at[i];
  c7(&i, kid->n);
  drop(kid);
  q->at[i] = NULL;
}
static void ad(Q *q, Q *r) {
  Q *kid = q->kid[0];
  c1(r, 1);
// expected-error@+1 {{'kid' is given up while 'q->kid[0]' still owns its block [weavec-safe:owner-moved]}}
  drop(kid);
  q->kid[0] = NULL;
}
int main(void) {
  Q *q = calloc(1, sizeof *q);
  if (!q)
    return 1;
  a0(q);
  a1(q);
  a2(q);
  a3(q);
  a4(q);
  a5(q);
  a6(q);
  a7(q);
  a8(q);
  a9(q);
  aa(q);
  ab(q);
  ac(q, 0);
// expected-error@+1 {{'q->kid[0]' and 'q' overlap, and 'ad' may change owners through argument 1 [weavec-safe:call-alias]}}
  ad(q, q->kid[0]);
  drop(q);
  return 0;
}
