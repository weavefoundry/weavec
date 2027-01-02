// RFC 0043, amendment 333: such deletions that lose a subtree, leave a node
// in two places or use it after its release, each with errors that say what
// is lost.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct level {
  int price;
  struct level *WEAVEC_OWNED left, *WEAVEC_OWNED right, *up;
};
struct book {
  struct level *WEAVEC_OWNED root;
};
static void put(struct book *b, struct level *u, struct level *WEAVEC_OWNED v) {
  if (!u->up)
    b->root = v;
  else if (u->up->left == u)
    u->up->left = v;
  else
    u->up->right = v;
  if (v)
    v->up = u->up;
}
#define FIND                                                                   \
  if (!l->left || !l->right)                                                   \
    return;                                                                    \
  struct level *low = l->right;                                                \
  while (low->left)                                                            \
    low = low->left;
#define FIRST                                                                  \
  if (low->up != l) {                                                          \
    low->up->left = low->right;                                                \
    if (low->right)                                                            \
      low->right->up = low->up;                                                \
    low->right = l->right;                                                     \
    low->right->up = low;                                                      \
  }
#define INLINE                                                                 \
  if (!l->up)                                                                  \
    b->root = low;                                                             \
  else if (l->up->left == l)                                                   \
    l->up->left = low;                                                         \
  else                                                                         \
    l->up->right = low;
// the right subtree is lost
void b1(struct book *b, struct level *l) {
  FIND if (low->up != l) { low->up->left = low->right; }
  low->left = l->left;
  low->left->up = low;
  low->up = l->up;
// expected-error@+3 {{'low' is moved into 'l->up->right' while 'low->right' was moved out of it and not assigned [weavec-safe:owner-moved]}}
// expected-error@+2 {{'low' is moved into 'l->up->left' while 'low->right' was moved out of it and not assigned [weavec-safe:owner-moved]}}
// expected-error@+1 {{'low' is moved into 'b->root' while 'low->right' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  INLINE
// expected-error@+1 {{'l->right' may still own its block when 'l' is released [weavec-safe:owner-leak]}}
  free(l);
// expected-error@+1 {{'b->root->right' is left moved when 'b1' returns [weavec-safe:owner-moved]}}
}
// the left subtree is lost
void b2(struct book *b, struct level *l) {
  FIND FIRST low->up = l->up;
  INLINE
// expected-error@+1 {{'l->left' may still own its block when 'l' is released [weavec-safe:owner-leak]}}
  free(l);
}
// the node is in two places
void b3(struct book *b, struct level *l) {
  FIND low->left = l->left;
  low->left->up = low;
  low->up = l->up;
// expected-error@+3 {{'l->up->right' is an owner and 'low' is a borrow, not an owner [weavec-safe:owner-source]}}
// expected-error@+2 {{'l->up->left' is an owner and 'low' is a borrow, not an owner [weavec-safe:owner-source]}}
// expected-error@+1 {{'b->root' is an owner and 'low' is a borrow, not an owner [weavec-safe:owner-source]}}
  INLINE
  free(l);
}
// used after it was released
int b4(struct book *b, struct level *l) {
  if (!l->left || !l->right)
    return 0;
  struct level *low = l->right;
  while (low->left)
    low = low->left;
  FIRST
  low->left = l->left;
  low->left->up = low;
  low->up = l->up;
  INLINE
  free(l);
// expected-error@+1 {{'l' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  return l->price;
}
// the next node is released instead
int b5(struct book *b, struct level *l) {
  if (!l->left || !l->right)
    return 0;
  struct level *low = l->right;
  while (low->left)
    low = low->left;
  FIRST
  low->left = l->left;
  low->left->up = low;
  low->up = l->up;
  INLINE
// expected-error@+1 {{'low' is given up again after it was moved into 'l->up->right' [weavec-safe:owner-moved]}}
  free(low);
// expected-error@+1 {{returning while 'l' may still own its block [weavec-safe:owner-leak]}}
  return 0;
}
// the test is the wrong way round
void b6(struct book *b, struct level *l) {
  FIND if (low->up == l) {
    low->up->left = low->right;
    low->right = l->right;
    low->right->up = low;
  }
// expected-error@+1 {{'low' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  low->left = l->left;
  low->left->up = low;
  low->up = l->up;
  INLINE
// expected-error@+1 {{'l->right' may still own its block when 'l' is released [weavec-safe:owner-leak]}}
  free(l);
}
// never released
void b7(struct book *b, struct level *l) {
  FIND FIRST low->left = l->left;
  low->left->up = low;
  low->up = l->up;
  INLINE
// expected-error@+1 {{returning while 'l' may still own its block [weavec-safe:owner-leak]}}
}
// low->right is lost
void b8(struct book *b, struct level *l) {
  FIND if (low->up != l) {
    low->up->left = NULL;
    low->right = l->right;
    low->right->up = low;
  }
  low->left = l->left;
  low->left->up = low;
  low->up = l->up;
  INLINE
  free(l);
}
