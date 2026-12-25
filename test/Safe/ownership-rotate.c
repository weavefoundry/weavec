// RFC 0043 amendment 76: a rotation, which gives a node to its own child, and
// a node released once its children are in locals.
// RUN: %weavec_cc -DACCEPT -fsyntax-only %s
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

struct tree {
  int key, height;
  struct tree *WEAVEC_OWNED left;
  struct tree *WEAVEC_OWNED right;
};
void update(struct tree *n);
void tree_free(struct tree *WEAVEC_OWNED n);
struct tree *WEAVEC_OWNED take_min(struct tree *WEAVEC_OWNED n,
                                   struct tree *WEAVEC_OWNED *min);

struct tree *WEAVEC_OWNED rotate_right(struct tree *WEAVEC_OWNED y) {
  struct tree *x = y->left;
  struct tree *t = x->right;
  x->right = y;
  y->left = t;
  update(y);
  update(x);
  return x;
}
struct tree *WEAVEC_OWNED rotate_left(struct tree *WEAVEC_OWNED x) {
  struct tree *y = x->right;
  x->right = y->left;
  y->left = x;
  update(x);
  update(y);
  return y;
}
// Both rotations of one side.
void rotate_at(struct tree *WEAVEC_OWNED *slot) {
  struct tree *y = *slot;
  struct tree *x = y->left;
  y->left = x->right;
  x->right = y;
  *slot = x;
}
struct tree *WEAVEC_OWNED remove_root(struct tree *WEAVEC_OWNED root) {
  struct tree *left = root->left;
  struct tree *right = root->right;
  free(root);
  if (!right)
    return left;
  struct tree *WEAVEC_OWNED min = NULL;
  right = take_min(right, &min);
  min->left = left;
  min->right = right;
  return min;
}

#ifndef ACCEPT
// Nothing assigns the place the child was in.
struct tree *WEAVEC_OWNED cycle(struct tree *WEAVEC_OWNED y) {
  struct tree *x = y->left;
  struct tree *t = x->right;
  x->right = y; // expected-error {{'y' is moved into 'x->right' while 'y->left->right' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  update(y); // expected-error {{was moved out of it and not assigned [weavec-safe:owner-moved]}}
  y->left = t;
  return x; // expected-error {{'x' was taken from 'y' before the call to 'update',}} // expected-error {{'x' is given up while 'y->left' still owns its block [weavec-safe:owner-moved]}}
}
#endif
