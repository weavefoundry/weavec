// RFC 0043, amendment 333: a node is deleted from a binary tree with pointers
// to the parents, in several ways; a subtree that is lost, and a pointer to a
// parent that is wrong, stop the program.
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O0 -g %s -o %t0
// RUN: %t0 | FileCheck %s
// RUN: not --crash %t0 1 2>&1 | FileCheck %s --check-prefix=LOST
// RUN: not --crash %t0 1 2 2>&1 | FileCheck %s --check-prefix=ASTRAY
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O2 -g %s -o %t2
// RUN: %t2 | FileCheck %s
// RUN: not --crash %t2 1 2>&1 | FileCheck %s --check-prefix=LOST
// RUN: not --crash %t2 1 2 2>&1 | FileCheck %s --check-prefix=ASTRAY
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -fweavec-safe-checks=full -O2 -g %s -o %tf
// RUN: %tf | FileCheck %s
// CHECK: {{^}}same{{$}}
// LOST: weavec: owner-leak at {{.*}}: 'low->right' is assigned over while it owns a block
// ASTRAY: weavec: owner-leak at {{.*}}: 'low' is taken out of 'l->right', which owns another block
#include <stdio.h>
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
static void e0(struct book *b, struct level *l) {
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
static void e1(struct book *b, struct level *l) {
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
static void e2(struct book *b, struct level *l) {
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
static void e3(struct book *b, struct level *l) {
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
static void e4(struct book *b, struct level *l) {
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
static void f1(struct book *b, struct level *l) {
  if (!l->left || !l->right)
    return;
  FIND FIRST low->left = l->left;
  low->left->up = low;
  put(b, l, low);
  free(l);
}
static void f2(struct book *b, struct level *l) {
  if (!l->left || !l->right)
    return;
  FIND FIRST low->up = l->up;
  INLINE
  low->left = l->left;
  low->left->up = low;
  free(l);
}
static void f3(struct book *b, struct level *l) {
  if (!l->left || !l->right)
    return;
  FIND FIRSTI low->up = l->up;
  INLINE
  low->left = l->left;
  low->left->up = low;
  free(l);
}
static void f4(struct book *b, struct level *l) {
  if (!l->left || !l->right)
    return;
  FIND FIRSTI low->left = l->left;
  low->left->up = low;
  low->up = l->up;
  INLINE
  free(l);
}
static void f5(struct book *b, struct level *l) {
  if (!l->left || !l->right)
    return;
  FIND FIRSTI low->left = l->left;
  low->left->up = low;
  put(b, l, low);
  free(l);
}

static void one(struct book *b, struct level *l) {
  struct level *child = l->left ? l->left : l->right;
  put(b, l, child);
  free(l);
}
static struct level *find(struct book *b, int k) {
  struct level *l = b->root;
  while (l && l->price != k)
    l = k < l->price ? l->left : l->right;
  return l;
}
static void insert(struct book *b, int k) {
  struct level *up = NULL, *WEAVEC_OWNED *at = &b->root;
  while (*at) {
    if ((*at)->price == k)
      return;
    up = *at;
    at = k < up->price ? &up->left : &up->right;
  }
  *at = calloc(1, sizeof **at);
  if (*at) {
    (*at)->price = k;
    (*at)->up = up;
  }
}
static int show(const struct level *l, const struct level *up,
                unsigned long *h) {
  if (!l)
    return 0;
  if (l->up != up) {
    puts("bad link");
    exit(1);
  }
  int n = show(l->left, l, h);
  *h = *h * 31 + (unsigned)l->price;
  return n + 1 + show(l->right, l, h);
}
static void drop(struct level *WEAVEC_OWNED l) {
  if (!l)
    return;
  drop(l->left);
  drop(l->right);
  free(l);
}
static void any(unsigned way, struct book *b, struct level *l) {
  switch (way) {
  case 0:
    e0(b, l);
    break;
  case 1:
    e1(b, l);
    break;
  case 2:
    e2(b, l);
    break;
  case 3:
    e3(b, l);
    break;
  case 4:
    e4(b, l);
    break;
  case 5:
    f1(b, l);
    break;
  case 6:
    f2(b, l);
    break;
  case 7:
    f3(b, l);
    break;
  case 8:
    f4(b, l);
    break;
  case 9:
    f5(b, l);
    break;
  }
}

// What `low` had on its right is lost, or the links back are wrong.
static void lost(struct book *b, struct level *l) {
  (void)b;
  FIND if (low->up != l) {
    low->up->left = NULL;
    low->right = l->right;
    low->right->up = low;
  }
  low->left = l->left;
  low->left->up = low;
  put(b, l, low);
  free(l);
}
static void astray(struct book *b, struct level *WEAVEC_ESCAPES l) {
  b->root->right->left->up = l;
  f5(b, l);
}
static void wrong(int which) {
  struct book b = {0};
  const int in[] = {4, 2, 8, 6, 7, 9};
  for (int i = 0; i < 6; i++)
    insert(&b, in[i]);
  if (which == 2)
    lost(&b, b.root);
  else
    astray(&b, b.root);
  puts("went on");
  exit(0);
}
int main(int argc, char **argv) {
  (void)argv;
  if (argc > 1)
    wrong(argc);
  struct book b = {0};
  unsigned r = 1;
  char in[64] = {0};
  for (int i = 0; i < 40000; i++) {
    r = r * 1103515245u + 12345u;
    int k = (int)((r >> 8) % 64);
    if (r & 0x10000000) {
      insert(&b, k);
      in[k] = 1;
    } else {
      struct level *l = find(&b, k);
      if (l && l->left && l->right)
        any((r >> 16) % 10, &b, l);
      else if (l)
        one(&b, l);
      in[k] = 0;
    }
    unsigned long h = 0, g = 0;
    int n = show(b.root, NULL, &h), m = 0;
    for (int j = 0; j < 64; j++)
      if (in[j]) {
        g = g * 31 + (unsigned)j;
        m++;
      }
    if (n != m || g != h) {
      printf("differs at %d\n", i);
      exit(1);
    }
  }
  puts("same");
  drop(b.root);
  return 0;
}
