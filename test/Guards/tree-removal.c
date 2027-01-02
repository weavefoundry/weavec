// RFC 0043, amendments 331 and 332: a node is deleted from a binary tree that
// has no pointers to the parents, in the ways in which programs write it, and
// what the rules cannot know is compared when the program runs.
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O0 -g %s -o %t0
// RUN: %t0 | FileCheck %s
// RUN: not --crash %t0 1 2>&1 | FileCheck %s --check-prefix=LOST
// RUN: not --crash %t0 1 2 2>&1 | FileCheck %s --check-prefix=LOST
// RUN: not --crash %t0 1 2 3 2>&1 | FileCheck %s --check-prefix=OTHER
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O2 -g %s -o %t2
// RUN: %t2 | FileCheck %s
// RUN: not --crash %t2 1 2>&1 | FileCheck %s --check-prefix=LOST
// RUN: not --crash %t2 1 2 2>&1 | FileCheck %s --check-prefix=LOST
// RUN: not --crash %t2 1 2 3 2>&1 | FileCheck %s --check-prefix=OTHER
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -fweavec-safe-checks=full -O2 -g %s -o %tf
// RUN: %tf | FileCheck %s
// CHECK: {{^}}1{{$}}
// LOST: weavec: owner-leak at {{.*}}: 'l' is released while 'l->right' owns a block
// OTHER: weavec: owner-leak at {{.*}}: 'l' is taken out of 'up->left', which owns another block
#include <stdio.h>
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
static void two(struct level *l) {
  struct level **low = &l->right;
  while ((*low)->left)
    low = &(*low)->left;
  struct level *m = *low;
  l->price = m->price;
  *low = m->right;
  free(m);
}
static void d1(struct book *b, int k) {
  WALK if (!l) return;
  if (l->left && l->right) {
    two(l);
    return;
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
static void d2(struct book *b, int k) {
  WALK if (!l) return;
  if (l->left && l->right) {
    two(l);
    return;
  }
  struct level *child;
  if (!l->left)
    child = l->right;
  else
    child = l->left;
  if (l == b->root)
    b->root = child;
  else if (k < up->price)
    up->left = child;
  else
    up->right = child;
  free(l);
}
static void d3(struct book *b, int k) {
  WALK if (!l) return;
  if (!l->left || !l->right) {
    struct level *child = l->left ? l->left : l->right;
    if (!up)
      b->root = child;
    else if (up->left == l)
      up->left = child;
    else
      up->right = child;
    free(l);
    return;
  }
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
static void d4(struct book *b, int k) {
  struct level **at = &b->root;
  while (*at && (*at)->price != k)
    at = k < (*at)->price ? &(*at)->left : &(*at)->right;
  struct level *l = *at;
  if (!l)
    return;
  if (!l->left) {
    *at = l->right;
    free(l);
    return;
  }
  if (!l->right) {
    *at = l->left;
    free(l);
    return;
  }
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
static void insert(struct book *b, int k) {
  struct level **at = &b->root;
  while (*at) {
    if ((*at)->price == k)
      return;
    at = k < (*at)->price ? &(*at)->left : &(*at)->right;
  }
  *at = calloc(1, sizeof **at);
  if (*at)
    (*at)->price = k;
}
static int show(const struct level *l, unsigned long *h) {
  if (!l)
    return 0;
  int n = show(l->left, h);
  *h = *h * 31 + (unsigned)l->price;
  return n + 1 + show(l->right, h);
}
static void drop(struct level *WEAVEC_OWNED l) {
  if (!l)
    return;
  drop(l->left);
  drop(l->right);
  free(l);
}
// The value of the next node is copied, which is released.
static void d5(struct book *b, int k) {
  WALK if (!l) return;
  if (!l->left || !l->right) {
    d1(b, k);
    return;
  }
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
static void f4(struct book *b, int k) {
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
static struct level *WEAVEC_OWNED mk(int p, struct level *WEAVEC_OWNED l,
                                     struct level *WEAVEC_OWNED r) {
  struct level *n = malloc(sizeof *n);
  if (!n)
    abort();
  *n = (struct level){p, l, r};
  return n;
}
// A child is lost where there are two.
static void b1(struct book *b, int k) {
  WALK if (!l) return;
  if (!up)
    b->root = l->left;
  else if (up->left == l)
    up->left = l->left;
  else
    up->right = l->left;
  free(l);
}
static void b2(struct book *b, int k) {
  WALK if (!l) return;
  struct level *child;
  if (l->left)
    child = l->left;
  else
    child = l->right;
  if (l == b->root)
    b->root = child;
  else if (up->left == l)
    up->left = child;
  else
    up->right = child;
  free(l);
}
static void b3(struct book *b, int k) {
  WALK if (!l || !up || l->right) return;
  up->left = l->left;
  free(l);
}
int main(int argc, char **argv) {
  (void)argv;
  if (argc > 1) {
    struct book o = {
        mk(4, mk(2, mk(1, NULL, NULL), mk(3, NULL, NULL)), mk(6, NULL, NULL))};
    if (argc == 2)
      b1(&o, 2);
    else if (argc == 3)
      b2(&o, 2);
    else
      b3(&o, 6);
    drop(o.root);
    puts("went on");
    return 0;
  }
  static void (*const ways[])(struct book *, int) = {d1, d2, d3, d4, d5, f4};
  struct book b = {0};
  unsigned r = 1;
  char in[64] = {0};
  for (int i = 0; i < 20000; i++) {
    r = r * 1103515245u + 12345u;
    int k = (int)((r >> 8) % 64);
    if (r & 0x10000000) {
      insert(&b, k);
      in[k] = 1;
    } else {
      ways[(r >> 20) % 6](&b, k);
      in[k] = 0;
    }
    unsigned long h = 0, g = 0;
    int n = show(b.root, &h), m = 0;
    for (int j = 0; j < 64; j++)
      if (in[j]) {
        g = g * 31 + (unsigned)j;
        m++;
      }
    if (n != m || g != h) {
      printf("differs at %d\n", i);
      drop(b.root);
      return 1;
    }
  }
  for (int k = 0; k < 64; k++)
    d1(&b, k);
  printf("%d\n", b.root == NULL);
  drop(b.root);
  return 0;
}
