// RFC 0043 amendment 193: a function starts its caller's struct if both arms of
// an `if` or a `?:` set each owner; what a `?:` tests is done on both ways.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
};
struct hub {
  pthread_mutex_t lock;
  struct node *WEAVEC_OWNED first;
  int n;
};

static int byResult(struct hub *WEAVEC_UNSHARED h) {
  memset(h, 0, sizeof *h);
  return pthread_mutex_init(&h->lock, NULL) == 0 ? 0 : -1;
}
static int startsEach(struct hub *WEAVEC_UNSHARED h, int zero) {
  if (zero) {
    memset(h, 0, sizeof *h);
  } else {
    h->first = NULL;
    h->n = 1;
  }
  return pthread_mutex_init(&h->lock, NULL);
}
static int leaves(struct hub *WEAVEC_UNSHARED h, int count) {
  if (count < 0) {
    h->first = NULL;
    return -1;
  } else {
    h->first = NULL;
    h->n = count;
  }
  return pthread_mutex_init(&h->lock, NULL) ? -1 : 0;
}
int startsOne(struct hub *WEAVEC_UNSHARED h, int zero) {
  if (zero) {
    h->n = 0;
  } else {
    h->first = NULL; // expected-error {{'h->first' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    h->n = 1;
  }
  return 0;
}

int uses(int zero) {
  struct hub a, b, c;
  struct hub d = {0};
  if (byResult(&a) != 0)
    return 1;
  if (startsEach(&b, zero) != 0)
    return 1;
  if (leaves(&c, zero) != 0)
    return 1;
  startsOne(&d, zero);
  free(a.first);
  free(b.first);
  free(c.first);
  return 0;
}
