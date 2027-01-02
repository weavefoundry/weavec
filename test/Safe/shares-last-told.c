// RFC 0064 amendment 15: a function that gives a share up and says whether it
// was the last.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct rc {
  int WEAVEC_REFCOUNT n;
};
struct arc {
  atomic_int WEAVEC_REFCOUNT n;
};
struct obj {
  struct rc rc;
  int x;
};
struct aobj {
  struct arc rc;
  int x;
};
static int last1(struct rc *WEAVEC_OWNED_IF(return == 0) c) {
  c->n--;
  return c->n == 0;
}
static bool last2(struct rc *WEAVEC_OWNED_IF(!return) c) { return --c->n == 0; }
static bool last3(struct rc *WEAVEC_OWNED_IF(!return) c) {
  if (--c->n > 0)
    return false;
  return true;
}
static int left(struct rc *WEAVEC_OWNED_IF(return != 0) c) { return --c->n; }
static bool last4(struct arc *WEAVEC_OWNED_IF(!return) c) {
  return atomic_fetch_sub(&c->n, 1) == 1;
}
static bool last5(struct rc *WEAVEC_OWNED_IF(!return) c) { return !--c->n; }
static int bad1(struct rc *WEAVEC_OWNED_IF(return == 0) c) {
  c->n--;
// expected-error@+1 {{returning a negative number after 'c' was given up by 'c->n--', and 'WEAVEC_OWNED_IF(return == 0)' leaves it to the caller then [weavec-safe:owner-moved]}}
  return c->n == 1;
}
static int bad2(struct rc *WEAVEC_OWNED_IF(return != 0) c) {
  c->n--;
// expected-error@+1 {{returning a negative number while 'c' may still own its block, which 'WEAVEC_OWNED_IF(return != 0)' says that the function took [weavec-safe:owner-leak]}}
  return c->n == 0;
}
static bool bad3(struct rc *WEAVEC_OWNED_IF(!return) c) {
  if (--c->n > 0)
// expected-error@+1 {{returning true after 'c' was given up by '--c->n', and 'WEAVEC_OWNED_IF(!return)' leaves it to the caller then [weavec-safe:owner-moved]}}
    return true;
// expected-error@+1 {{returning false while 'c' may still own its block, which 'WEAVEC_OWNED_IF(!return)' says that the function took [weavec-safe:owner-leak]}}
  return false;
}
struct holder {
  struct rc *WEAVEC_OWNED p;
  struct arc *WEAVEC_OWNED q;
};
void d1(struct rc *WEAVEC_OWNED o) {
  if (last1(o))
    free(o);
}
void d2(struct rc *WEAVEC_OWNED o) {
  if (last2(o))
    free(o);
}
void d3(struct rc *WEAVEC_OWNED o) {
  if (last3(o))
    free(o);
}
void d4(struct rc *WEAVEC_OWNED o) {
  if (left(o) == 0)
    free(o);
}
void d5(struct rc *WEAVEC_OWNED o) {
  if (!left(o))
    free(o);
}
void d6(struct arc *WEAVEC_OWNED o) {
  if (last4(o))
    free(o);
}
void d7(struct rc *WEAVEC_OWNED o) {
  if (last5(o))
    free(o);
}
void h1(struct holder *h) {
  if (last1(h->p))
    free(h->p);
  h->p = NULL;
}
void h2(struct holder *h) {
  if (left(h->p) == 0)
    free(h->p);
  h->p = NULL;
}
void h3(struct holder *h) {
  if (last4(h->q))
    free(h->q);
  h->q = NULL;
}
void h4(struct holder *h) {
  if (h->p && last1(h->p)) {
    free(h->p);
  }
  h->p = NULL;
}
void h5(struct holder *h) {
  if (!last1(h->p)) {
    h->p = NULL;
    return;
  }
  free(h->p);
  h->p = NULL;
}
void e1(struct rc *WEAVEC_OWNED o) {
  if (!last1(o))
// expected-error@+1 {{'o' is used after it was moved to 'last1' [weavec-safe:owner-moved]}}
    free(o);
// expected-error@+1 {{returning while 'o' may still own its block [weavec-safe:owner-leak]}}
}
// expected-error@+1 {{returning while 'o' may still own its block [weavec-safe:owner-leak]}}
void e2(struct rc *WEAVEC_OWNED o) { last1(o); }
void e3(struct holder *h) {
  if (!last1(h->p))
// expected-error@+1 {{'h->p' is used after it was moved to 'last1' [weavec-safe:owner-moved]}}
    free(h->p);
// expected-error@+1 {{'h->p' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  h->p = NULL;
}
void e4(struct holder *h) {
// expected-error@+1 {{'h->p' is released by 'free', and it is one share of its block: others may have one [weavec-safe:owner-count]}}
  free(h->p);
  h->p = NULL;
}
void e5(struct holder *h) {
  if (left(h->p))
// expected-error@+1 {{'h->p' is used after it was moved to 'left' [weavec-safe:owner-moved]}}
    free(h->p);
// expected-error@+1 {{'h->p' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  h->p = NULL;
}
void e6(struct holder *h) {
  if (last1(h->p))
    free(h->p);
// expected-error@+1 {{'h->p' is left moved when 'e6' returns [weavec-safe:owner-moved]}}
}
void e7(struct holder *h, struct holder *k) {
  if (last1(h->p))
// expected-error@+1 {{'k->p' is released by 'free', and it is one share of its block: others may have one [weavec-safe:owner-count]}}
    free(k->p);
// expected-error@+1 {{'h->p' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  h->p = NULL;
// expected-error@+1 {{'k->p' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  k->p = NULL;
}
int use(struct rc *c);
void e8(struct rc *WEAVEC_OWNED o) {
  if (last1(o)) {
    free(o);
    return;
  }
// expected-error@+1 {{'o' is used after it was moved to 'last1' [weavec-safe:owner-moved]}}
  use(o);
}
