// A number that is read from a block beside the block itself is read before
// the call (RFC 0043, amendment 360).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct node {
  struct node *WEAVEC_OWNED left, *WEAVEC_OWNED right;
  unsigned weight;
  double at;
};
static struct node *WEAVEC_OWNED join(unsigned weight,
                                      struct node *WEAVEC_OWNED left,
                                      struct node *WEAVEC_OWNED right,
                                      double at) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  *n = (struct node){left, right, weight, at};
  return n;
}
struct node *WEAVEC_OWNED alone(struct node *WEAVEC_OWNED n) {
  return join(n->weight, n, NULL, n->at);
}
struct node *WEAVEC_OWNED both(struct node *WEAVEC_OWNED a,
                               struct node *WEAVEC_OWNED b) {
  return join(a->weight + b->weight, a, b, b->at);
}
/* A pointer is not read before the call. */
static struct node *WEAVEC_OWNED after(const unsigned *weight,
                                       struct node *WEAVEC_OWNED left) {
  unsigned w = left->weight;
// expected-error@+2 {{'left->left' may still own its block when 'left' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'left->right' may still own its block when 'left' is released [weavec-safe:owner-leak]}}
  free(left);
  return join(w + *weight, NULL, NULL, 0);
}
struct node *WEAVEC_OWNED points(struct node *WEAVEC_OWNED n) {
// expected-error@+1 {{'n' is moved to 'after' (argument 2) and passed to it again (argument 1) [weavec-safe:owner-moved]}}
  return after(&n->weight, n);
}
