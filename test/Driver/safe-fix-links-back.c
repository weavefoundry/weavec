// RFC 0061, amendment 92: a link back to a parent, `low->left->up = low;`, is
// no rival of the place that owns the node, which is the one `weavec fix`
// writes the annotation on.
// RUN: rm -rf %t && mkdir %t && cp %s %t/t.c
// RUN: cd %t && %weavec fix t.c -- -std=gnu17 > fix.txt
// RUN: FileCheck %s < %t/t.c
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe %t/t.c
#include <stdlib.h>

struct level {
  int price, side;
  struct level *left, *right, *up;
};
// CHECK: struct level *WEAVEC_OWNED roots[2];
struct book {
  struct level *roots[2];
};

struct level *level_at(struct book *b, int side, int price) {
  struct level **at = &b->roots[side], *up = NULL;
  while (*at && (*at)->price != price) {
    up = *at;
    at = price < up->price ? &up->left : &up->right;
  }
  if (!*at) {
    struct level *l = calloc(1, sizeof *l);
    if (!l)
      return NULL;
    l->price = price;
    l->side = side;
    l->up = up;
    *at = l;
  }
  return *at;
}

void level_remove(struct book *b, struct level *l) {
  struct level **at = !l->up             ? &b->roots[l->side]
                      : l->up->left == l ? &l->up->left
                                         : &l->up->right;
  if (l->left && l->right) {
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
    low->left = l->left;
    low->left->up = low;
    low->up = l->up;
    *at = low;
  } else {
    struct level *child = l->left ? l->left : l->right;
    if (child)
      child->up = l->up;
    *at = child;
  }
  free(l);
}
