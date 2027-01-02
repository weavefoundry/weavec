// RFC 0043 amendment 281: the deletion that textbooks have, in many
// spellings. The program checks the tree after each; where a pointer to the
// parent is wrong, so that a subtree would be lost, the program stops.
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O2 -g %s -o %t
// RUN: env WEAVEC_RT_LEAKS=1 %t | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t wrong 2>&1 | FileCheck %s --check-prefix=WRONG
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O0 -g %s -o %t0
// RUN: env WEAVEC_RT_LEAKS=1 %t0 | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t0 wrong 2>&1 | FileCheck %s --check-prefix=WRONG
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -fweavec-safe-checks=full -O2 -g %s -o %tf
// RUN: env WEAVEC_RT_LEAKS=1 %tf | FileCheck %s --check-prefix=FINE
// RUN: not --crash %tf wrong 2>&1 | FileCheck %s --check-prefix=WRONG
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -fweavec-checks=verify -O2 -g %s -o %tv
// RUN: env WEAVEC_RT_LEAKS=1 %tv | FileCheck %s --check-prefix=FINE
// RUN: not --crash %tv wrong 2>&1 | FileCheck %s --check-prefix=WRONG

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
  int count;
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
static struct n *find(const struct t *t, int k) {
  struct n *n = t->root;
  while (n && n->k != k)
    n = k < n->k ? n->left : n->right;
  return n;
}
#define least min
void n344del(struct t *t, struct n *z) {
  if (!z->left) {
    put(t, z, z->right);
    z->right = NULL;
  } else if (!z->right) {
    put(t, z, z->left);
    z->left = NULL;
  } else {
    struct n *y = min(z->right);
    if (y->up != z) {
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
    z->left = z->right = NULL;
  }
  free(z);
}
void n344drop(struct t *t, struct n *z) {
  if (!z->left) {
    put(t, z, z->right);
    z->right = NULL;
    free(z);
  } else if (!z->right) {
    put(t, z, z->left);
    z->left = NULL;
    free(z);
  }
}
void n345d1(struct t *t, struct n *z) {
  if (!z->left || !z->right)
    return;
  struct n *y = min(z->right);
  put(t, y, y->right);
  y->right = z->right;
  if (y->right)
    y->right->up = y;
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  free(z);
}
void n345d2(struct t *t, struct n *z) {
  if (!z->left || !z->right)
    return;
  struct n *y = min(z->right);
  put(t, y, y->right);
  y->right = z->right;
  if (y->right)
    y->right->up = y;
  y->left = z->left;
  y->left->up = y;
  put(t, z, y);
  free(z);
}
void n345d3(struct t *t, struct n *z) {
  struct n *y = min(z->right);
  if (y != z->right) {
    put(t, y, y->right);
    y->right = z->right;
    y->right->up = y;
  } else
    z->right = NULL;
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  free(z);
}
void n345d4(struct t *t, struct n *z) {
  struct n *y = z->right;
  while (y->left)
    y = y->left;
  if (y->up != z) {
    put(t, y, y->right);
    y->right = z->right;
    y->right->up = y;
  }
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  free(z);
}
void n345d5(struct t *t, struct n *z) {
  struct n *y = z->right;
  if (!y->left) {
    put(t, z, y);
    y->left = z->left;
    if (y->left)
      y->left->up = y;
    free(z);
  }
}
void n378f1(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z || (z->left && z->right))
    return;
  put(t, z, z->left ? z->left : z->right);
  free(z);
}
void n378f2(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  if (!z->left)
    put(t, z, z->right);
  else if (!z->right)
    put(t, z, z->left);
  else
    return;
  free(z);
}
void n378f3(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  if (!z->left)
    put(t, z, z->right);
  else if (!z->right)
    put(t, z, z->left);
  else {
    struct n *y = min(z->right);
    if (y->up != z) {
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  free(z);
}
void n378f4(struct t *t, int k) {
  struct n *z = t->root;
  while (z && z->k != k)
    z = k < z->k ? z->left : z->right;
  if (!z)
    return;
  if (!z->left)
    put(t, z, z->right);
  else if (!z->right)
    put(t, z, z->left);
  else {
    struct n *y = min(z->right);
    if (y->up != z) {
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  free(z);
}
void n378f5(struct t *t, struct n *z) {
  struct n *x, *p;
  if (!z->left) {
    x = z->right;
    p = z->up;
    put(t, z, z->right);
  } else if (!z->right) {
    x = z->left;
    p = z->up;
    put(t, z, z->left);
  } else
    return;
  free(z);
  if (x)
    x->k = x->k;
  if (p)
    p->k = p->k;
}
void n378f6(struct t *t, struct n *z) {
  struct n *x, *p;
  if (!z->left) {
    x = z->right;
    p = z->up;
    put(t, z, z->right);
  } else if (!z->right) {
    x = z->left;
    p = z->up;
    put(t, z, z->left);
  } else {
    struct n *y = min(z->right);
    x = y->right;
    if (y->up == z)
      p = y;
    else {
      p = y->up;
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  free(z);
  if (x)
    x->k = x->k;
  if (p)
    p->k = p->k;
}
void n378f7(struct t *t, struct n *z) {
  struct n *p = z->up;
  if (!z->left)
    put(t, z, z->right);
  else if (!z->right)
    put(t, z, z->left);
  else {
    struct n *y = min(z->right);
    p = y->up == z ? y : y->up;
    if (y->up != z) {
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  for (; p; p = p->up)
    p->k += 0;
  free(z);
}
void n378f8(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z, *x, *p;
  if (!z->left) {
    x = z->right;
    p = z->up;
    put(t, z, z->right);
  } else if (!z->right) {
    x = z->left;
    p = z->up;
    put(t, z, z->left);
  } else {
    y = min(z->right);
    x = y->right;
    if (y->up == z)
      p = y;
    else {
      p = y->up;
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  free(z);
  if (x)
    x->k = x->k;
  if (p)
    p->k = p->k;
}
void n379g1(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z || !z->right)
    return;
  struct n *y = min(z->right);
  put(t, y, y->right);
  z->k = z->k;
  y->right = NULL;
  if (y->left)
    abort();
  free(y);
}
void n379g2(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z || !z->right)
    return;
  struct n *y = min(z->right);
  if (y->up != z) {
    put(t, y, y->right);
    z->k = z->k;
    y->right = NULL;
    if (y->left)
      abort();
    free(y);
  }
}
void n379g3(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z || !z->right)
    return;
  struct n *y = min(z->right);
  put(t, y, y->right);
  y->right = z->right;
  if (y->right)
    y->right->up = y;
  put(t, z, y);
  y->left = z->left;
  if (y->left)
    y->left->up = y;
  free(z);
}
void n379g4(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z || !z->right || !z->left)
    return;
  struct n *y = min(z->right);
  if (y->up != z) {
    put(t, y, y->right);
    y->right = z->right;
    y->right->up = y;
  }
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  free(z);
}
void n382k1(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z;
  if (!z->left) {
    put(t, z, z->right);
  } else
    return;
  free(z);
}
void n382k2(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z;
  int was = y->k;
  if (!z->left) {
    put(t, z, z->right);
  } else
    return;
  free(z);
  if (was)
    t->count--;
}
void n382k3(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z || !z->left || !z->right)
    return;
  struct n *y = z;
  int was = y->k;
  y = min(z->right);
  was = y->k;
  if (y->up != z) {
    put(t, y, y->right);
    y->right = z->right;
    y->right->up = y;
  }
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  free(z);
  if (was)
    t->count--;
}
void n382k4(struct t *t, struct n *z) {
  if (!z->left || !z->right)
    return;
  struct n *y = z;
  int was = y->k;
  y = min(z->right);
  was = y->k;
  if (y->up != z) {
    put(t, y, y->right);
    y->right = z->right;
    y->right->up = y;
  }
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  free(z);
  if (was)
    t->count--;
}
void n382k5(struct t *t, struct n *z) {
  if (!z->left || !z->right)
    return;
  struct n *y;
  y = min(z->right);
  if (y->up != z) {
    put(t, y, y->right);
    y->right = z->right;
    y->right->up = y;
  }
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  free(z);
}
void n382k6(struct t *t, struct n *z) {
  struct n *y = z;
  if (!z->left)
    put(t, z, z->right);
  else if (!z->right)
    put(t, z, z->left);
  else {
    y = min(z->right);
    if (y->up != z) {
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  free(z);
}
void n384q1(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z, *p;
  if (!z->left) {
    p = z->up;
    put(t, z, z->right);
  } else {
    y = min(z->right);
    if (y->up == z)
      p = y;
    else
      p = 0;
    return;
  }
  free(z);
  if (p)
    p->k = p->k;
}
void n384q2(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z, *x;
  if (!z->left) {
    x = z->right;
    put(t, z, z->right);
  } else {
    y = min(z->right);
    x = y->right;
    return;
  }
  free(z);
  if (x)
    x->k = x->k;
}
void n384q3(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z;
  if (!z->left) {
    put(t, z, z->right);
  } else if (!z->right) {
    put(t, z, z->left);
  } else {
    y = min(z->right);
    if (y->up != z) {
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  free(z);
}
void n384q4(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z, *p;
  if (!z->left) {
    p = z->up;
    put(t, z, z->right);
  } else if (!z->right) {
    p = z->up;
    put(t, z, z->left);
  } else {
    y = min(z->right);
    if (y->up == z)
      p = y;
    else {
      p = y->up;
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  free(z);
  if (p)
    p->k = p->k;
}
void n384q5(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z, *x;
  if (!z->left) {
    x = z->right;
    put(t, z, z->right);
  } else if (!z->right) {
    x = z->left;
    put(t, z, z->left);
  } else {
    y = min(z->right);
    x = y->right;
    if (y->up != z) {
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  free(z);
  if (x)
    x->k = x->k;
}
static void pull(struct n *n) { n->k += 0; }
static void l0(struct t *t, struct n *z) {
  if (!z->left) {
    put(t, z, z->right);
    free(z);
    return;
  }
  if (!z->right) {
    put(t, z, z->left);
    free(z);
    return;
  }
  struct n *y = min(z->right);
  // WRONG: weavec: owner-leak at {{.*}}textbook-deletion.c:[[#@LINE+1]]{{(:[0-9]+)?}}: 'y' is taken out of 'z->right', which owns another block
  struct n *up = y->up == z ? y : y->up;
  if (y->up != z) {
    put(t, y, y->right);
    y->right = z->right;
    y->right->up = y;
  }
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  for (; up; up = up->up)
    pull(up);
  free(z);
}
static void l7(struct t *t, struct n *z) {
  struct n *p = z->up;
  if (!z->left)
    put(t, z, z->right);
  else if (!z->right)
    put(t, z, z->left);
  else {
    struct n *y = min(z->right);
    p = y->up == z ? y : y->up;
    if (y->up != z) {
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  free(z);
  while (p) {
    pull(p);
    p = p->up;
  }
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
    n344del(t, z);
    break;
  case 1:
    n344drop(t, z);
    break;
  case 2:
    n345d1(t, z);
    break;
  case 3:
    n345d2(t, z);
    break;
  case 4:
    if (z->left && z->right)
      n345d3(t, z);
    break;
  case 5:
    if (z->left && z->right)
      n345d4(t, z);
    break;
  case 6:
    if (z->left && z->right)
      n345d5(t, z);
    break;
  case 7:
    n378f1(t, key);
    break;
  case 8:
    n378f2(t, key);
    break;
  case 9:
    n378f3(t, key);
    break;
  case 10:
    n378f4(t, key);
    break;
  case 11:
    n378f5(t, z);
    break;
  case 12:
    n378f6(t, z);
    break;
  case 13:
    n378f7(t, z);
    break;
  case 14:
    n378f8(t, key);
    break;
  case 15:
    if (z->left && z->right)
      n379g1(t, key);
    break;
  case 16:
    if (z->left && z->right)
      n379g2(t, key);
    break;
  case 17:
    if (z->left && z->right)
      n379g3(t, key);
    break;
  case 18:
    n379g4(t, key);
    break;
  case 19:
    n382k1(t, key);
    break;
  case 20:
    n382k2(t, key);
    break;
  case 21:
    n382k3(t, key);
    break;
  case 22:
    n382k4(t, z);
    break;
  case 23:
    n382k5(t, z);
    break;
  case 24:
    n382k6(t, z);
    break;
  case 25:
    if (z->right)
      n384q1(t, key);
    break;
  case 26:
    if (z->right)
      n384q2(t, key);
    break;
  case 27:
    n384q3(t, key);
    break;
  case 28:
    n384q4(t, key);
    break;
  case 29:
    n384q5(t, key);
    break;
  case 30:
    l0(t, z);
    break;
  case 31:
    l7(t, z);
    break;
  }
}
int main(int argc, char **argv) {
  (void)argv;
  if (argc > 1) {
    struct t t = {NULL};
    int keys[] = {10, 5, 20, 15, 12};
    for (int i = 0; i < 5; i++)
      add(&t, keys[i]);
    struct n *y = find(&t, 12);
    y->up = t.root;
    fflush(stdout);
    l0(&t, t.root);
    puts("not stopped");
    drop(t.root);
    return 1;
  }
  unsigned seed = 1;
  for (int which = 0; which < 32; which++) {
    int total = 0;
    for (int round = 0; round < 60; round++) {
      struct t t = {NULL};
      for (int i = 0; i < 40; i++) {
        seed = seed * 1103515245u + 12345u;
        add(&t, 1 + (int)((seed >> 16) % 30));
      }
      for (int i = 0; i < 40; i++) {
        seed = seed * 1103515245u + 12345u;
        run(which, &t, 1 + (int)((seed >> 16) % 30));
        count(t.root, NULL, 0, 100);
      }
      total += count(t.root, NULL, 0, 100);
      drop(t.root);
      t.root = NULL;
    }
    printf("%d %d\n", which, total);
  }
  return 0;
}
// FINE-NOT: weavec:
// FINE: 31 {{[0-9]+}}
// FINE-NOT: weavec:
