// RFC 0043 amendments 278 to 280: every way to write the deletion of a node
// from a tree with pointers to the parent. The program checks the tree after
// each; the compiler compares the links that a node may still have when it is
// released.
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O2 -g %s -o %t
// RUN: env WEAVEC_RT_LEAKS=1 %t | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t both 2>&1 | FileCheck %s --check-prefix=BOTH
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O0 -g %s -o %t0
// RUN: env WEAVEC_RT_LEAKS=1 %t0 | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t0 both 2>&1 | FileCheck %s --check-prefix=BOTH
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -fweavec-safe-checks=full -O2 -g %s -o %tf
// RUN: env WEAVEC_RT_LEAKS=1 %tf | FileCheck %s --check-prefix=FINE
// RUN: not --crash %tf both 2>&1 | FileCheck %s --check-prefix=BOTH
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -fweavec-checks=verify -O2 -g %s -o %tv
// RUN: env WEAVEC_RT_LEAKS=1 %tv | FileCheck %s --check-prefix=FINE
// RUN: not --crash %tv both 2>&1 | FileCheck %s --check-prefix=BOTH

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct n {
  int k;
  struct n *WEAVEC_OWNED left, *WEAVEC_OWNED right;
  struct n *up;
};
struct t {
  struct n *WEAVEC_OWNED root;
};
static void put(struct t *t, struct n *u, struct n *WEAVEC_OWNED v) {
  if (!u->up)
    t->root = v;
  else if (u == u->up->left)
    u->up->left = v;
  else
    u->up->right = v;
  if (v)
    v->up = u->up;
}
static struct n *min(struct n *x) {
  while (x->left)
    x = x->left;
  return x;
}
void j1(struct t *t, struct n *z) {
  struct n *l = z->left, *r = z->right;
  if (!l)
    put(t, z, r);
  else if (!r)
    put(t, z, l);
  else
    return;
  free(z);
}
void j2(struct t *t, struct n *z) {
  struct n *l = z->left, *r = z->right;
  struct n *c;
  if (!l)
    c = r;
  else if (!r)
    c = l;
  else
    return;
  if (!z->up)
    t->root = c;
  else if (z == z->up->left)
    z->up->left = c;
  else
    z->up->right = c;
  if (c)
    c->up = z->up;
  free(z);
}
void j3(struct t *t, struct n *z) {
  struct n *l = z->left, *r = z->right;
  if (l && r)
    return;
  struct n *c = l ? l : r;
  if (!z->up)
    t->root = c;
  else if (z == z->up->left)
    z->up->left = c;
  else
    z->up->right = c;
  if (c)
    c->up = z->up;
  free(z);
}
void j4(struct t *t, struct n *z) {
  if (z->left && z->right) {
    struct n *y = min(z->right);
    z->k = y->k;
    z = y;
  }
  struct n *c = z->left ? z->left : z->right;
  if (!z->up)
    t->root = c;
  else if (z == z->up->left)
    z->up->left = c;
  else
    z->up->right = c;
  if (c)
    c->up = z->up;
  free(z);
}
void j5(struct t *t, struct n *z) {
  if (z->left && z->right) {
    struct n *y = min(z->right);
    z->k = y->k;
    z = y;
  }
  struct n *c = z->left ? z->left : z->right;
  put(t, z, c);
  free(z);
}
void j6(struct t *t, struct n *z) {
  struct n *y = z;
  if (z->left && z->right) {
    y = min(z->right);
    z->k = y->k;
  }
  put(t, y, y->left ? y->left : y->right);
  free(y);
}
void j7(struct t *t, struct n *z) {
  if (z->left && z->right) {
    struct n *y = min(z->right);
    z->k = y->k;
    j7(t, y);
    return;
  }
  put(t, z, z->left ? z->left : z->right);
  free(z);
}
void j8(struct t *t, struct n *z) {
  if (z->left && z->right) {
    struct n *y = min(z->right);
    z->k = y->k;
    j8(t, y);
    return;
  }
  if (z->left)
    put(t, z, z->left);
  else
    put(t, z, z->right);
  free(z);
}
void h1(struct t *t, int key) {
  struct n *a = t->root;
  while (a && a->k != key)
    a = key < a->k ? a->left : a->right;
  if (!a || a->left || a->right)
    return;
  put(t, a, NULL);
  free(a);
}
void h2(struct t *t) {
  struct n *a = t->root;
  if (!a || a->left || a->right)
    return;
  put(t, a, NULL);
  free(a);
}
void h3(struct t *t, int key) {
  struct n *a = t->root;
  while (a && a->k != key)
    a = key < a->k ? a->left : a->right;
  if (!a)
    return;
  if (a->left && a->right)
    return;
  put(t, a, a->left ? a->left : a->right);
  free(a);
}
void h4(struct t *t, int key) {
  struct n *a = t->root;
  while (a && a->k != key)
    a = key < a->k ? a->left : a->right;
  if (!a)
    return;
  struct n *c = a->left, *d = a->right;
  if (c && d)
    return;
  if (!c)
    c = d;
  put(t, a, c);
  free(a);
}
void h5(struct t *t, int key) {
  struct n *a = t->root;
  while (a && a->k != key)
    a = key < a->k ? a->left : a->right;
  if (!a || a->left)
    return;
  put(t, a, a->right);
  free(a);
}
void h7(struct t *t, struct n *z) {
  if (z->left && z->right)
    return;
  struct n *c = z->left, *d = z->right;
  put(t, z, c ? c : d);
  free(z);
}
void h8(struct t *t, struct n *z) {
  struct n *c = z->left;
  if (z->left && z->right)
    return;
  if (!c)
    c = z->right;
  put(t, z, c);
  free(z);
}
void h9(struct t *t, struct n *z) {
  struct n *c = z->left, *d = z->right;
  if (c && d)
    return;
  if (!c)
    c = d;
  if (!z->up)
    t->root = c;
  else if (z == z->up->left)
    z->up->left = c;
  else
    z->up->right = c;
  if (c)
    c->up = z->up;
  free(z);
}
void k1(struct t *t, struct n *z0) {
  struct n *z = z0;
  if (z->left && z->right) {
    struct n *y = min(z->right);
    z->k = y->k;
    z = y;
  }
  struct n *c = z->left ? z->left : z->right;
  put(t, z, c);
  free(z);
}
void k2(struct t *t, struct n *z0) {
  struct n *z = z0;
  if (z->left && z->right) {
    struct n *y = min(z->right);
    z->k = y->k;
    z = y;
  }
  struct n *c = z->left ? z->left : z->right;
  if (!z->up)
    t->root = c;
  else if (z == z->up->left)
    z->up->left = c;
  else
    z->up->right = c;
  if (c)
    c->up = z->up;
  free(z);
}
void k3(struct t *t, int key) {
  struct n *z = t->root;
  while (z && z->k != key)
    z = key < z->k ? z->left : z->right;
  if (!z)
    return;
  if (z->left && z->right) {
    struct n *y = min(z->right);
    z->k = y->k;
    z = y;
  }
  struct n *c = z->left ? z->left : z->right;
  put(t, z, c);
  free(z);
}
void k4(struct t *t, int key) {
  struct n *z = t->root;
  while (z && z->k != key)
    z = key < z->k ? z->left : z->right;
  if (!z)
    return;
  struct n *y = z;
  if (z->left && z->right) {
    y = min(z->right);
    z->k = y->k;
  }
  struct n *c = y->left ? y->left : y->right;
  put(t, y, c);
  free(y);
}
void k5(struct t *t, int key) {
  struct n *z = t->root;
  while (z && z->k != key)
    z = key < z->k ? z->left : z->right;
  if (!z)
    return;
  if (z->left && z->right) {
    struct n *y = z->right;
    while (y->left)
      y = y->left;
    z->k = y->k;
    z = y;
  }
  struct n *c = z->left;
  if (!c)
    c = z->right;
  if (!z->up)
    t->root = c;
  else if (z == z->up->left)
    z->up->left = c;
  else
    z->up->right = c;
  if (c)
    c->up = z->up;
  free(z);
}

void both(struct t *t, struct n *z) {
  struct n *c = z->left ? z->left : z->right;
  put(t, z, c);
  // BOTH: weavec: owner-leak at {{.*}}picked-child.c:[[#@LINE+1]]{{(:[0-9]+)?}}: 'z' is released while 'z->right' owns a block
  free(z);
}
static void add(struct t *t, int k) {
  struct n *WEAVEC_OWNED *at = &t->root;
  struct n *up = NULL;
  while (*at) {
    if ((*at)->k == k)
      return;
    up = *at;
    at = k < up->k ? &up->left : &up->right;
  }
  struct n *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->k = k;
  n->up = up;
  *at = n;
}
static struct n *find(struct t *t, int k) {
  struct n *a = t->root;
  while (a && a->k != k)
    a = k < a->k ? a->left : a->right;
  return a;
}
static int count(const struct n *n, const struct n *up, int lo, int hi) {
  if (!n)
    return 0;
  if (n->up != up || n->k <= lo || n->k >= hi) {
    puts("BROKEN");
    exit(1);
  }
  return 1 + count(n->left, n, lo, n->k) + count(n->right, n, n->k, hi);
}
static void drop(struct n *WEAVEC_OWNED n) {
  if (!n)
    return;
  drop(n->left);
  drop(n->right);
  free(n);
}
static void run(int which, struct t *t, int key) {
  struct n *z = find(t, key);
  if (!z)
    return;
  switch (which) {
  case 0:
    j1(t, z);
    break;
  case 1:
    j2(t, z);
    break;
  case 2:
    j3(t, z);
    break;
  case 3:
    j4(t, z);
    break;
  case 4:
    j5(t, z);
    break;
  case 5:
    j6(t, z);
    break;
  case 6:
    j7(t, z);
    break;
  case 7:
    j8(t, z);
    break;
  case 8:
    h1(t, key);
    break;
  case 9:
    h2(t);
    break;
  case 10:
    h3(t, key);
    break;
  case 11:
    h4(t, key);
    break;
  case 12:
    h5(t, key);
    break;
  case 13:
    h7(t, z);
    break;
  case 14:
    h8(t, z);
    break;
  case 15:
    h9(t, z);
    break;
  case 16:
    k1(t, z);
    break;
  case 17:
    k2(t, z);
    break;
  case 18:
    k3(t, key);
    break;
  case 19:
    k4(t, key);
    break;
  case 20:
    k5(t, key);
    break;
  }
}
static unsigned next(unsigned seed) { return seed * 1103515245u + 12345u; }
int main(int argc, char **argv) {
  if (argc > 1 && strcmp(argv[1], "both") == 0) {
    struct t t = {NULL};
    add(&t, 2);
    add(&t, 1);
    add(&t, 3);
    struct n *z = find(&t, 2);
    if (z)
      both(&t, z);
    drop(t.root);
    puts("unreached");
    return 0;
  }
  unsigned seed = 1;
  for (int which = 0; which < 21; which++) {
    int total = 0;
    for (int round = 0; round < 60; round++) {
      struct t t = {NULL};
      for (int i = 0; i < 40; i++) {
        seed = next(seed);
        add(&t, 1 + (int)((seed >> 16) % 30));
      }
      for (int i = 0; i < 40; i++) {
        seed = next(seed);
        run(which, &t, 1 + (int)((seed >> 16) % 30));
        count(t.root, NULL, 0, 100);
      }
      total += count(t.root, NULL, 0, 100);
      drop(t.root);
      t.root = NULL;
    }
    printf("%d %d\n", which, total);
  }
  puts("done");
  return 0;
}
// FINE-NOT: weavec:
// FINE: 20 {{[0-9]+}}
// FINE-NEXT: done
// FINE-NOT: weavec:
