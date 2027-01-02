// RFC 0043, amendments 331 and 332: a node is deleted from a binary tree that
// has no pointers to the parents, in the ways in which textbooks write it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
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

// A node with at most one child.
void a1(struct book *b, int k) {
  WALK if (!l || (l->left && l->right)) return;
  struct level *child = l->left ? l->left : l->right;
  if (!up)
    b->root = child;
  else if (up->left == l)
    up->left = child;
  else
    up->right = child;
  free(l);
}
void a2(struct book *b, int k) {
  WALK if (!l || (l->left && l->right)) return;
  struct level *child;
  if (l->left)
    child = l->left;
  else
    child = l->right;
  if (!up)
    b->root = child;
  else if (up->left == l)
    up->left = child;
  else
    up->right = child;
  free(l);
}
void a3(struct book *b, int k) {
  WALK if (!l || (l->left && l->right)) return;
  struct level *child = l->left ? l->left : l->right;
  if (l == b->root)
    b->root = child;
  else if (up->left == l)
    up->left = child;
  else
    up->right = child;
  free(l);
}
void a4(struct book *b, int k) {
  WALK if (!l || (l->left && l->right)) return;
  struct level *child = l->left ? l->left : l->right;
  if (up == NULL)
    b->root = child;
  else if (k < up->price)
    up->left = child;
  else
    up->right = child;
  free(l);
}
void a5(struct book *b, int k) {
  WALK if (!l) return;
  if (l->right)
    return;
  if (!up)
    b->root = l->left;
  else if (up->left == l)
    up->left = l->left;
  else
    up->right = l->left;
  free(l);
}
void a6(struct book *b, int k) {
  WALK if (!l) return;
  struct level *child;
  if (!l->left)
    child = l->right;
  else if (!l->right)
    child = l->left;
  else
    return;
  if (!up)
    b->root = child;
  else if (up->left == l)
    up->left = child;
  else
    up->right = child;
  free(l);
}

void na1(struct book *b, int k) {
  WALK if (!l || (l->left && l->right)) return;
  struct level *child;
  if (!l->left)
    child = l->right;
  else
    child = l->left;
  if (!up)
    b->root = child;
  else if (up->left == l)
    up->left = child;
  else
    up->right = child;
  free(l);
}
void na2(struct book *b, int k) {
  WALK if (!l || (l->left && l->right)) return;
  struct level *child;
  if (l->left)
    child = l->left;
  else
    child = l->right;
  if (l == b->root)
    b->root = child;
  else if (k < up->price)
    up->left = child;
  else
    up->right = child;
  free(l);
}
void na3(struct book *b, int k) {
  WALK if (!l || (l->left && l->right)) return;
  struct level *child;
  if (l->left)
    child = l->left;
  else
    child = l->right;
  if (!up)
    b->root = child;
  else if (k < up->price)
    up->left = child;
  else
    up->right = child;
  free(l);
}

// The node is given, and the value of the one after it is copied into it.
void g1(struct level *l) {
  struct level *above = l, *low = l->right;
  while (low->left) {
    above = low;
    low = low->left;
  }
  l->price = low->price;
  if (above == l)
    l->right = low->right;
  else
    above->left = low->right;
  free(low);
}
void g2(struct level *l) {
  struct level *above = NULL, *low = l->right;
  while (low->left) {
    above = low;
    low = low->left;
  }
  l->price = low->price;
  if (!above)
    l->right = low->right;
  else
    above->left = low->right;
  free(low);
}
void g3(struct level *l) {
  struct level *above = l, *low = l->right;
  while (low->left) {
    above = low;
    low = low->left;
  }
  l->price = low->price;
  if (above == l)
    above->right = low->right;
  else
    above->left = low->right;
  free(low);
}
void g4(struct level *l) {
  struct level *above = l, *low = l->right;
  while (low->left) {
    above = low;
    low = low->left;
  }
  l->price = low->price;
  if (above->left == low)
    above->left = low->right;
  else
    above->right = low->right;
  free(low);
}
void g5(struct level *l) {
  struct level *above = l, *low = l->right;
  while (low->left) {
    above = low;
    low = low->left;
  }
  l->price = low->price;
  if (low == l->right)
    l->right = low->right;
  else
    above->left = low->right;
  free(low);
}
void g6(struct level *l) {
  struct level *above = l, *low = l->right;
  while (low->left) {
    above = low;
    low = low->left;
  }
  l->price = low->price;
  if (above != l)
    above->left = low->right;
  else
    above->right = low->right;
  free(low);
}

// The one after it takes its place.
void h1(struct level * WEAVEC_OWNED * at) {
  struct level *l = *at;
  struct level *above = l, *low = l->right;
  while (low->left) {
    above = low;
    low = low->left;
  }
  if (above == l) {
    low->left = l->left;
    *at = low;
  } else {
    above->left = low->right;
    low->right = l->right;
    low->left = l->left;
    *at = low;
  }
  free(l);
}
void h2(struct level * WEAVEC_OWNED * at) {
  struct level *l = *at;
  struct level *above = l, *low = l->right;
  while (low->left) {
    above = low;
    low = low->left;
  }
  if (above != l) {
    above->left = low->right;
    low->right = l->right;
  }
  low->left = l->left;
  *at = low;
  free(l);
}
void h3(struct level * WEAVEC_OWNED * at) {
  struct level *l = *at;
  struct level *above = NULL, *low = l->right;
  while (low->left) {
    above = low;
    low = low->left;
  }
  if (above) {
    above->left = low->right;
    low->right = l->right;
  }
  low->left = l->left;
  *at = low;
  free(l);
}
struct level *WEAVEC_OWNED h4(struct level *WEAVEC_OWNED l) {
  struct level *above = l, *low = l->right;
  while (low->left) {
    above = low;
    low = low->left;
  }
  if (above != l) {
    above->left = low->right;
    low->right = l->right;
  }
  low->left = l->left;
  free(l);
  return low;
}
void h5(struct level * WEAVEC_OWNED * at) {
  struct level *l = *at, *low;
  if (!l->right->left) {
    low = l->right;
  } else {
    struct level *above = l->right;
    while (above->left->left)
      above = above->left;
    low = above->left;
    above->left = low->right;
    low->right = l->right;
  }
  low->left = l->left;
  *at = low;
  free(l);
}

// Both of them were found by a walk.
void f1(struct book *b, int k) {
  WALK if (!l || !l->left || !l->right) return;
  struct level *above = l, *low = l->right;
  while (low->left) {
    above = low;
    low = low->left;
  }
  if (above != l) {
    above->left = low->right;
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
// the value is copied, the successor released
void f2(struct book *b, int k) {
  WALK if (!l || !l->left || !l->right) return;
  struct level *above = l, *low = l->right;
  while (low->left) {
    above = low;
    low = low->left;
  }
  l->price = low->price;
  if (above == l)
    above->right = low->right;
  else
    above->left = low->right;
  free(low);
}
void f3(struct book *b, int k) {
  WALK if (!l || !l->left || !l->right) return;
  struct level *above = l, *low = l->right;
  while (low->left) {
    above = low;
    low = low->left;
  }
  l->price = low->price;
  if (above->left == low)
    above->left = low->right;
  else
    above->right = low->right;
  free(low);
}
// one way for all: the successor becomes the node to release
void f4(struct book *b, int k) {
  WALK if (!l) return;
  if (l->left && l->right) {
    struct level *low = l->right;
    up = l;
    while (low->left) {
      up = low;
      low = low->left;
    }
    l->price = low->price;
    l = low;
  }
  struct level *child = l->left ? l->left : l->right;
  if (!up)
    b->root = child;
  else if (up->left == l)
    up->left = child;
  else
    up->right = child;
  free(l);
}
