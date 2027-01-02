// RFC 0043, amendments 331 and 332: deletions from a binary tree that lose a
// subtree, keep one twice, or use what was released.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct level {
  int price;
  struct level *WEAVEC_OWNED left, *WEAVEC_OWNED right;
};
struct book {
  struct level *WEAVEC_OWNED root;
};
#define WALK                                                                   \
  struct level *up = NULL, *l = b->root;                                       \
  while (l && l->price != k) {                                                 \
    up = l;                                                                    \
    l = k < l->price ? l->left : l->right;                                     \
  }
#define LOW                                                                    \
  struct level *above = l, *low = l->right;                                    \
  while (low->left) {                                                          \
    above = low;                                                               \
    low = low->left;                                                           \
  }

// a child is lost
void b1(struct book *b, int k) {
  WALK if (!l) return;
  if (!up)
    b->root = l->left;
  else if (up->left == l)
    up->left = l->left;
  else
    up->right = l->left;
  free(l);
}
// used after
int b2(struct book *b, int k) {
  WALK if (!l || l->right) return 0;
  if (!up)
    b->root = l->left;
  else if (up->left == l)
    up->left = l->left;
  else
    up->right = l->left;
  free(l);
// expected-error@+1 {{'l' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  return l->price;
}
// not taken out on one way
void b3(struct book *b, int k) {
  WALK if (!l || l->right) return;
  if (!up)
    b->root = l->left;
  else if (up->left == l)
    up->left = l->left;
// expected-error@+1 {{'l' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  free(l);
}
// one way does not release
void b4(struct book *b, int k) {
  WALK if (!l || l->right) return;
  if (!up) {
    b->root = l->left;
    free(l);
  } else if (up->left == l) {
    up->left = l->left;
  } else {
    up->right = l->left;
    free(l);
  }
// expected-error@+1 {{'l' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
// the child is kept twice
void b5(struct book *b, int k) {
  WALK if (!l || l->right || !up) return;
  up->right = l->left;
// expected-error@+2 {{'l->left' is used after it was moved into 'up->right' [weavec-safe:owner-moved]}}
// expected-error@+1 {{'up' points into what 'b->root->left' owned before it was replaced [weavec-safe:stale-borrow]}}
  up->left = l->left;
  free(l);
}
// the child is read through the tree after
int b6(struct book *b, int k) {
  WALK if (!l || l->right || !up) return 0;
  struct level *child = l->left;
  up->right = child;
  free(l);
  return child ? child->price : 0;
}
// the child is released
void b7(struct book *b, int k) {
  WALK if (!l || l->right || !up) return;
  up->right = l->left;
// expected-error@+1 {{'l->left' is used after it was moved into 'up->right' [weavec-safe:owner-moved]}}
  free(l->left);
  free(l);
}
// neither null test says which child is kept
void c1(struct book *b, int k, int flag) {
  WALK if (!l) return;
  struct level *child;
  if (flag)
    child = l->left;
  else
    child = l->right;
  if (l == b->root)
    b->root = child;
  else
    up->right = child;
// expected-error@+2 {{'l->left' may still own its block when 'l' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'l->right' may still own its block when 'l' is released [weavec-safe:owner-leak]}}
  free(l);
}
// another node is released
void c2(struct book *b, struct level *l) {
  struct level *child;
  if (l->left)
    child = l->left;
  else
    child = l->right;
  if (l == b->root)
    b->root = child;
  else
    l->price = 2;
// expected-error@+1 {{'l' is used after it was taken out of the place that owns it on some paths only [weavec-safe:owner-moved]}}
  free(l);
// expected-error@+1 {{'child' goes out of scope while it may still own its block, when 'l == b->root' is false [weavec-safe:owner-leak]}}
}

// The one after the node takes its place.
// l's right subtree lost
void s1(struct book *b, int k) {
  WALK if (!l || !l->left || !l->right) return;
// expected-error@+2 {{'l->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'low' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  LOW if (above != l) { above->left = low->right; }
  low->left = l->left;
  if (!up)
    b->root = low;
  else if (up->left == l)
    up->left = low;
  else
    up->right = low;
  free(l);
// expected-error@+1 {{'b->root->right' is left moved when 's1' returns [weavec-safe:owner-moved]}}
}
// l's left subtree lost
void s2(struct book *b, int k) {
  WALK if (!l || !l->left || !l->right) return;
// expected-error@+2 {{'l->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'low' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  LOW if (above != l) {
    above->left = low->right;
// expected-error@+1 {{'l->right' is 'b->root->right', which was moved into 'low' [weavec-safe:owner-moved]}}
    low->right = l->right;
  }
  if (!up)
    b->root = low;
  else if (up->left == l)
    up->left = low;
  else
    up->right = low;
// expected-error@+1 {{'l->left' may still own its block when 'l' is released [weavec-safe:owner-leak]}}
  free(l);
}
// low stays below above
void s3(struct book *b, int k) {
  WALK if (!l || !l->left || !l->right) return;
  LOW if (above != l) { low->right = l->right; }
// expected-error@+1 {{'low' points into what 'l->right' owned before it was moved into 'low->right' [weavec-safe:stale-borrow]}}
  low->left = l->left;
  if (!up)
// expected-error@+1 {{'b->root' is an owner and 'low' is a borrow, not an owner [weavec-safe:owner-source]}}
    b->root = low;
  else if (up->left == l)
// expected-error@+2 {{'low' points into what 'l->left' owned before it was moved into 'low->left' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'up->left' is an owner and 'low' is a borrow, not an owner [weavec-safe:owner-source]}}
    up->left = low;
  else
// expected-error@+2 {{'low' points into what 'l->left' owned before it was moved into 'low->left' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'up->right' is an owner and 'low' is a borrow, not an owner [weavec-safe:owner-source]}}
    up->right = low;
// expected-error@+1 {{'l->right' may still own its block when 'l' is released [weavec-safe:owner-leak]}}
  free(l);
}
// no test of above
void s4(struct book *b, int k) {
  WALK if (!l || !l->left || !l->right) return;
// expected-error@+2 {{'l->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'low' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  LOW above->left = low->right;
// expected-error@+1 {{'l->right' is 'b->root->right', which was moved into 'low' [weavec-safe:owner-moved]}}
  low->right = l->right;
  low->left = l->left;
  if (!up)
    b->root = low;
  else if (up->left == l)
    up->left = low;
  else
    up->right = low;
  free(l);
// expected-error@+1 {{'b->root->right->right' is left moved when 's4' returns [weavec-safe:owner-moved]}}
}
// released node is used
void s5(struct book *b, int k, int *out) {
  WALK if (!l || !l->left || !l->right) return;
// expected-error@+2 {{'l->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'low' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  LOW if (above != l) {
    above->left = low->right;
// expected-error@+1 {{'l->right' is 'b->root->right', which was moved into 'low' [weavec-safe:owner-moved]}}
    low->right = l->right;
  }
  low->left = l->left;
  if (!up)
    b->root = low;
  else if (up->left == l)
    up->left = low;
  else
    up->right = low;
  free(l);
// expected-error@+1 {{'above' points into what 'b->root->left' owned before it was replaced [weavec-safe:stale-borrow]}}
  *out = above->price;
}
// wrong released
void s6(struct book *b, int k) {
  WALK if (!l || !l->left || !l->right) return;
  LOW if (above != l) {
    above->left = low->right;
// expected-error@+1 {{'l->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    low->right = l->right;
  }
// expected-error@+2 {{'low' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
// expected-error@+1 {{'l->left' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  low->left = l->left;
  if (!up)
    b->root = low;
  else if (up->left == l)
    up->left = low;
  else
    up->right = low;
// expected-error@+2 {{'low' points into what 'b->root->left' owned before it was replaced [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'low' is given up again after it was moved into 'up->right' [weavec-safe:owner-moved]}}
  free(low);
// expected-error@+1 {{'l' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
// the wrong link of up, checked at run time
void s7(struct book *b, int k) {
  WALK if (!l || !l->left || !l->right) return;
// expected-error@+2 {{'l->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'low' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  LOW if (above != l) {
    above->left = low->right;
// expected-error@+1 {{'l->right' is 'b->root->right', which was moved into 'low' [weavec-safe:owner-moved]}}
    low->right = l->right;
  }
  low->left = l->left;
  if (!up)
    b->root = low;
  else
    up->left = low;
  free(l);
}
// swapped links
void s8(struct book *b, int k) {
  WALK if (!l || !l->left || !l->right) return;
// expected-error@+2 {{'l->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'low' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  LOW if (above != l) {
    above->right = low->right;
// expected-error@+1 {{'l->right' is 'b->root->right', which was moved into 'low' [weavec-safe:owner-moved]}}
    low->right = l->right;
  }
  low->left = l->left;
  if (!up)
    b->root = low;
  else if (up->left == l)
    up->left = low;
  else
    up->right = low;
  free(l);
}
