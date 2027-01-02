// RFC 0043, amendment 334: a node is deleted from a tree through a pointer to
// the link that it is in, and the child that takes its place is picked by a
// '?:'.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
#include <stdlib.h>
#include <weavec.h>
struct level {
  int price, side;
  struct level *WEAVEC_OWNED left, *WEAVEC_OWNED right, *up;
};
struct book {
  struct level *WEAVEC_OWNED roots[2];
  struct level *WEAVEC_OWNED one;
};
void a1(struct book *b, struct level *l) {
  struct level **at = !l->up             ? &b->one
                      : l->up->left == l ? &l->up->left
                                         : &l->up->right;
  struct level *child = l->left ? l->left : l->right;
  if (child)
    child->up = l->up;
  *at = child;
  free(l);
}
void a2(struct book *b, struct level *l) {
  struct level **at = !l->up             ? &b->one
                      : l->up->left == l ? &l->up->left
                                         : &l->up->right;
  if (l->left && l->right)
    return;
  struct level *child = l->left ? l->left : l->right;
  if (child)
    child->up = l->up;
  *at = child;
  free(l);
}
void a3(struct book *b, struct level *l) {
  struct level **at = !l->up             ? &b->one
                      : l->up->left == l ? &l->up->left
                                         : &l->up->right;
  if (l->left && l->right)
    return;
  struct level *child = l->left ? l->left : l->right;
  *at = child;
  free(l);
}
void a4(struct book *b, struct level *l) {
  struct level **at = !l->up             ? &b->roots[l->side]
                      : l->up->left == l ? &l->up->left
                                         : &l->up->right;
  if (l->left && l->right)
    return;
  struct level *child = l->left ? l->left : l->right;
  if (child)
    child->up = l->up;
  *at = child;
  free(l);
}
void a5(struct book *b, struct level *l) {
  if (l->left && l->right)
    return;
  struct level **at = !l->up             ? &b->one
                      : l->up->left == l ? &l->up->left
                                         : &l->up->right;
  struct level *child = l->left ? l->left : l->right;
  if (child)
    child->up = l->up;
  *at = child;
  free(l);
}
void a6(struct book *b, struct level *l) {
  struct level **at = &b->one;
  if (l->left && l->right)
    return;
  struct level *child = l->left ? l->left : l->right;
  *at = child;
  free(l);
}
void a7(struct book *b, struct level *l) {
  struct level **at = &b->one;
  if (l->up)
    at = l->up->left == l ? &l->up->left : &l->up->right;
  if (l->left && l->right)
    return;
  struct level *child = l->left ? l->left : l->right;
  if (child)
    child->up = l->up;
  *at = child;
  free(l);
}
void a8(struct book *b, struct level *l) {
  struct level **at = !l->up             ? &b->one
                      : l->up->left == l ? &l->up->left
                                         : &l->up->right;
  if (l->left && l->right)
    return;
  struct level *child = l->left;
  if (!child)
    child = l->right;
  if (child)
    child->up = l->up;
  *at = child;
  free(l);
}
#define LOW(l)                                                                 \
  struct level *low = l->right;                                                \
  while (low->left)                                                            \
    low = low->left;                                                           \
  if (low->up != l) {                                                          \
    low->up->left = low->right;                                                \
    if (low->right)                                                            \
      low->right->up = low->up;                                                \
    low->right = l->right;                                                     \
    low->right->up = low;                                                      \
  }                                                                            \
  low->left = l->left;                                                         \
  low->left->up = low;                                                         \
  low->up = l->up;
void c1(struct book *b, struct level *l) {
  struct level **at = !l->up             ? &b->one
                      : l->up->left == l ? &l->up->left
                                         : &l->up->right;
  if (!l->left || !l->right)
    return;
  LOW(l)
  *at = low;
  free(l);
}
void c2(struct book *b, struct level *l) {
  struct level **at = &b->one;
  if (!l->left || !l->right)
    return;
  LOW(l)
  *at = low;
  free(l);
}
void c3(struct book *b, struct level *l) {
  struct level **at = &b->one;
  if (l->left && l->right) {
    LOW(l)
    *at = low;
  } else {
    struct level *child = l->left ? l->left : l->right;
    if (child)
      child->up = l->up;
    *at = child;
  }
  free(l);
}
void c4(struct book *b, struct level *l) {
  struct level **at = &b->one;
  if (l->up)
    at = l->up->left == l ? &l->up->left : &l->up->right;
  if (l->left && l->right) {
    LOW(l)
    *at = low;
  } else {
    struct level *child = l->left ? l->left : l->right;
    if (child)
      child->up = l->up;
    *at = child;
  }
  free(l);
}
void c5(struct book *b, struct level *l) {
  struct level **at = l->up->left == l ? &l->up->left : &l->up->right;
  if (l->left && l->right) {
    LOW(l)
    *at = low;
  } else {
    struct level *child = l->left ? l->left : l->right;
    if (child)
      child->up = l->up;
    *at = child;
  }
  free(l);
}
