// RFC 0043, amendment 333: a node is deleted from a binary tree with pointers
// to the parents, where the next node, which the function finds itself, takes
// its place.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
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
// CLRS, whose puts are functions
void e0(struct book *b, struct level *l) {
  if (!l->left || !l->right)
    return;
  struct level *low = l->right;
  while (low->left)
    low = low->left;
  if (low->up != l) {
    put(b, low, low->right);
    low->right = l->right;
    low->right->up = low;
  }
  put(b, l, low);
  low->left = l->left;
  low->left->up = low;
  free(l);
}
// the first one inline
void e1(struct book *b, struct level *l) {
  if (!l->left || !l->right)
    return;
  struct level *low = l->right;
  while (low->left)
    low = low->left;
  if (low->up != l) {
    low->up->left = low->right;
    if (low->right)
      low->right->up = low->up;
    low->right = l->right;
    low->right->up = low;
  }
  put(b, l, low);
  low->left = l->left;
  low->left->up = low;
  free(l);
}
// the second one
void e2(struct book *b, struct level *l) {
  if (!l->left || !l->right)
    return;
  struct level *low = l->right;
  while (low->left)
    low = low->left;
  if (low->up != l) {
    put(b, low, low->right);
    low->right = l->right;
    low->right->up = low;
  }
  low->left = l->left;
  low->left->up = low;
  low->up = l->up;
  if (!l->up)
    b->root = low;
  else if (l->up->left == l)
    l->up->left = low;
  else
    l->up->right = low;
  free(l);
}
// by the value
void e3(struct book *b, struct level *l) {
  (void)b;
  if (!l->left || !l->right)
    return;
  struct level *low = l->right;
  while (low->left)
    low = low->left;
  l->price = low->price;
  if (low->up == l)
    l->right = low->right;
  else
    low->up->left = low->right;
  if (low->right)
    low->right->up = low->up;
  free(low);
}
// with the place
void e4(struct book *b, struct level *l) {
  struct level **at = !l->up             ? &b->root
                      : l->up->left == l ? &l->up->left
                                         : &l->up->right;
  if (!l->left || !l->right)
    return;
  struct level *low = l->right;
  while (low->left)
    low = low->left;
  if (low->up != l) {
    put(b, low, low->right);
    low->right = l->right;
    low->right->up = low;
  }
  low->left = l->left;
  low->left->up = low;
  low->up = l->up;
  *at = low;
  free(l);
}
#define FIND                                                                   \
  struct level *low = l->right;                                                \
  while (low->left)                                                            \
    low = low->left;
#define FIRST                                                                  \
  if (low->up != l) {                                                          \
    put(b, low, low->right);                                                   \
    low->right = l->right;                                                     \
    low->right->up = low;                                                      \
  }
#define FIRSTI                                                                 \
  if (low->up != l) {                                                          \
    low->up->left = low->right;                                                \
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
void f1(struct book *b, struct level *l) {
  if (!l->left || !l->right)
    return;
  FIND FIRST low->left = l->left;
  low->left->up = low;
  put(b, l, low);
  free(l);
}
void f2(struct book *b, struct level *l) {
  if (!l->left || !l->right)
    return;
  FIND FIRST low->up = l->up;
  INLINE
  low->left = l->left;
  low->left->up = low;
  free(l);
}
void f3(struct book *b, struct level *l) {
  if (!l->left || !l->right)
    return;
  FIND FIRSTI low->up = l->up;
  INLINE
  low->left = l->left;
  low->left->up = low;
  free(l);
}
void f4(struct book *b, struct level *l) {
  if (!l->left || !l->right)
    return;
  FIND FIRSTI low->left = l->left;
  low->left->up = low;
  low->up = l->up;
  INLINE
  free(l);
}
void f5(struct book *b, struct level *l) {
  if (!l->left || !l->right)
    return;
  FIND FIRSTI low->left = l->left;
  low->left->up = low;
  put(b, l, low);
  free(l);
}
