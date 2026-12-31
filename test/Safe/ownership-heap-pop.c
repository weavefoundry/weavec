// The last element of a table, and the first, are one element where the table
// is empty after the last was taken: a return under that test gives it away
// once (RFC 0043, amendment 267).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
typedef struct E {
  int k;
} E;
typedef struct {
  E * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  size_t n, cap;
} H;
static E *WEAVEC_OWNED p1(H *h) { // good
  if (h->n == 0)
    return NULL;
  E *top = h->at[0];
  E *last = h->at[--h->n];
  size_t i = 0;
  if (h->n == 0)
    return top;
  for (;;) {
    size_t kid = 2 * i + 1;
    if (kid >= h->n)
      break;
    if (kid + 1 < h->n && h->at[kid + 1]->k < h->at[kid]->k)
      kid++;
    if (h->at[kid]->k >= last->k)
      break;
    h->at[i] = h->at[kid];
    i = kid;
  }
  h->at[i] = last;
  return top;
}
static E *WEAVEC_OWNED p2(H *h) { // good
  if (h->n == 0)
    return NULL;
  E *top = h->at[0];
  E *last = h->at[--h->n];
  if (h->n > 0)
    h->at[0] = last;
  return top;
}
static E *WEAVEC_OWNED p3(H *h) { // good
  if (h->n == 0)
    return NULL;
  E *top = h->at[0];
  h->n--;
  E *last = h->at[h->n];
  if (!h->n)
    return top;
  h->at[0] = last;
  return top;
}
static E *WEAVEC_OWNED p4(H *h) { // good
  if (!h->n)
    return NULL;
  E *top = h->at[0];
  h->n -= 1;
  if (h->n)
    h->at[0] = h->at[h->n];
  return top;
}
static E *WEAVEC_OWNED p5(H *h) { // good
  if (!h->n)
    return NULL;
  E *top = h->at[0];
  E *last = h->at[h->n - 1];
  h->n--;
  if (h->n > 0)
    h->at[0] = last;
  return top;
}
static E *WEAVEC_OWNED p6(H *h) { // good
  if (!h->n)
    return NULL;
  E *top = h->at[0];
  h->at[0] = h->at[--h->n];
  return top;
}
static E *WEAVEC_OWNED b1(H *h) {
  if (h->n == 0)
    return NULL;
  E *top = h->at[0];
  E *last = h->at[--h->n];
  if (h->n == 1)
// expected-error@+1 {{'top' is given up while 'h->at[0]' still owns its block [weavec-safe:owner-moved]}}
    return top;
  h->at[0] = last;
  return top;
}
static E *WEAVEC_OWNED b2(H *h) {
  if (h->n == 0)
    return NULL;
  E *top = h->at[0];
  E *last = h->at[--h->n];
  if (h->n == 0) {
    free(last);
// expected-error@+2 {{'top' points into what 'h->at[...]' owned before it was moved into 'last' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'top' is given up while 'h->at[0]' still owns its block [weavec-safe:owner-moved]}}
    return top;
  }
  h->at[0] = last;
// expected-error@+2 {{'top' points into what 'h->at[...]' owned before it was moved into 'last' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'top' is given up while 'h->at[0]' still owns its block [weavec-safe:owner-moved]}}
  return top;
}
static E *WEAVEC_OWNED b3(H *h) {
  if (h->n == 0)
    return NULL;
  E *top = h->at[1];
  E *last = h->at[--h->n];
  if (h->n == 0)
// expected-error@+1 {{'top' is given up while 'h->at[1]' still owns its block [weavec-safe:owner-moved]}}
    return top;
  h->at[1] = last;
  return top;
}
static E *WEAVEC_OWNED b4(H *h) {
  if (h->n == 0)
    return NULL;
  E *top = h->at[0];
  E *last = h->at[--h->n];
  h->n = 0;
  if (h->n == 0)
// expected-error@+3 {{'top' points into what 'h->at[...]' owned before it was moved into 'last' [weavec-safe:stale-borrow]}}
// expected-error@+2 {{'top' is given up while 'h->at[0]' still owns its block [weavec-safe:owner-moved]}}
// expected-error@+1 {{returning while 'last' may still own its block [weavec-safe:owner-leak]}}
    return top;
  h->at[0] = last;
// expected-error@+2 {{'top' points into what 'h->at[...]' owned before it was moved into 'last' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'top' is given up while 'h->at[0]' still owns its block [weavec-safe:owner-moved]}}
  return top;
}
int main(void) {
  H h = {0};
  free(p1(&h));
  free(p2(&h));
  free(p3(&h));
  free(p4(&h));
  free(p5(&h));
  free(p6(&h));
  free(b1(&h));
  free(b2(&h));
  free(b3(&h));
  free(b4(&h));
  free(h.at);
}
