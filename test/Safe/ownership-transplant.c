// RFC 0043 amendment 275: a helper, or the function itself, that puts a
// subtree in the place of a node, by the node's pointer to its parent, takes
// the node out. The node's children are what they were.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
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
struct n *WEAVEC_OWNED make(void);
static struct n *min(struct n *x) {
  while (x->left)
    x = x->left;
  return x;
}
void drop(struct t *t, struct n *z) {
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
void d1(struct t *t, struct n *z) {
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
void d2(struct t *t, struct n *z) {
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
void d5(struct t *t, struct n *z) {
  struct n *y = z->right;
  if (!y->left) {
    put(t, z, y);
    y->left = z->left;
    if (y->left)
      y->left->up = y;
    free(z);
  }
}
void e1(struct t *t, struct n *z) {
  struct n *y = z->right;
  if (!z->left) {
    put(t, z, y);
    free(z);
  }
}
void e2(struct t *t, struct n *z) {
  if (z->left)
    return;
  struct n *y = z->right;
  put(t, z, y);
  free(z);
}
void e3(struct t *t, struct n *z) {
  if (z->left)
    return;
  struct n *y = z->right;
  z->right = NULL;
  put(t, z, y);
  free(z);
}
void e5(struct t *t, struct n *z) {
  if (z->left && z->right)
    return;
  struct n *y;
  if (z->left) {
    y = z->left;
    z->left = NULL;
  } else {
    y = z->right;
    z->right = NULL;
  }
  put(t, z, y);
  free(z);
}
void g1(struct t *t, struct n *z) {
  if (z->left && z->right)
    return;
  struct n *c = z->left ? z->left : z->right;
  put(t, z, c);
  free(z);
}
void g2(struct t *t, struct n *z) {
  if (!z->left || !z->right) {
    struct n *c = z->left ? z->left : z->right;
    put(t, z, c);
    free(z);
  }
}
void g3(struct t *t, struct n *z) {
  if (z->left && z->right)
    return;
  struct n *c = z->left ? z->left : z->right;
  put(t, z, c);
  z->left = z->right = NULL;
  free(z);
}
void g5(struct t *t, struct n *z) {
  if (!z->left)
    put(t, z, z->right);
  else if (!z->right)
    put(t, z, z->left);
  else
    return;
  z->left = z->right = NULL;
  free(z);
}
void g6(struct t *t, struct n *z) {
  if (!z->left)
    put(t, z, z->right);
  else if (!z->right)
    put(t, z, z->left);
  else
    return;
  free(z);
}
void f1(struct t *t, struct n *z) {
  struct n **at = &t->root;
  while (*at && *at != z)
    at = z->k < (*at)->k ? &(*at)->left : &(*at)->right;
  struct n *g = *at;
  if (!g || (g->left && g->right))
    return;
  struct n *c = g->left ? g->left : g->right;
  *at = c;
  free(g);
}
void f2(struct t *t, struct n *z) {
  if (z->left && z->right)
    return;
  struct n *c = z->left ? z->left : z->right;
  if (!z->up)
    t->root = c;
  else if (z->up->left == z)
    z->up->left = c;
  else
    z->up->right = c;
  if (c)
    c->up = z->up;
  free(z);
}
void x1(struct t *t, struct n *z) {
  put(t, z, z->right);
// expected-error@+1 {{'z->left' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
}
void x2(struct t *t, struct n *z) {
  if (z->left || z->right)
    return;
  put(t, z, NULL);
  free(z);
// expected-error@+1 {{'z' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  z->k = 1;
}
void x4(struct t *t, struct n *z) {
  if (z->left)
    return;
  struct n *y = z->right;
  put(t, z, y);
// expected-error@+1 {{'y' is given up again after it was moved to 'put' [weavec-safe:owner-moved]}}
  free(y);
  free(z);
}
void x7(struct t *t, struct n *z) {
  if (z->left)
    return;
  struct n *y = z->right;
  if (y) {
// expected-error@+2 {{'y->left' may still own its block when 'y' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'y->right' may still own its block when 'y' is released [weavec-safe:owner-leak]}}
    free(y);
    put(t, z, NULL);
    free(z);
  }
}
void x8(struct t *t, struct n *z) {
  if (z->left)
    return;
  put(t, z, z->right);
  if (z->right)
// expected-error@+1 {{'z->right' is used after it was moved to 'put' [weavec-safe:owner-moved]}}
    z->right->k = 1;
  free(z);
}
void x12(struct t *t, struct n *z) {
  if (!z->left || !z->right)
    return;
  struct n *y = min(z->right);
  put(t, y, y->right);
  y->right = z->right;
  put(t, z, y);
// expected-error@+1 {{'z->left' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
}
void s1(struct t *t, struct n *z, struct n *WEAVEC_OWNED y) {
  if (z->left || z->right)
    abort();
  y->right = NULL;
  y->left = make();
  put(t, z, y);
  free(z);
  put(t, y, NULL);
// expected-error@+2 {{'y->left' may still own its block when 'y' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'y->right' may still own its block when 'y' is released [weavec-safe:owner-leak]}}
  free(y);
}
void s2(struct t *t, struct n *z) {
  if (!z->left || !z->right)
    return;
  struct n *y = min(z->right);
  put(t, y, y->right);
  y->right = z->right;
  y->left = z->left;
  put(t, z, y);
  free(z);
  put(t, y, NULL);
// expected-error@+2 {{'y->left' may still own its block when 'y' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'y->right' may still own its block when 'y' is released [weavec-safe:owner-leak]}}
  free(y);
}
void inline_3(struct t *t, struct n *z) {
  struct n *c;
  if (!z->left)
    c = z->right;
  else if (!z->right)
    c = z->left;
  else
    return;
  if (c)
    c->up = z->up;
  if (t->root == z)
    t->root = c;
  else if (z->up->left == z)
    z->up->left = c;
  else
    z->up->right = c;
  free(z);
}
void inline_4(struct t *t, struct n *z) {
  if (z->left && z->right)
    return;
  struct n *c = z->left;
  if (!c)
    c = z->right;
  if (!z->up)
    t->root = c;
  else if (z->up->left == z)
    z->up->left = c;
  else
    z->up->right = c;
  if (c)
    c->up = z->up;
  free(z);
}
void inline_5(struct t *t, struct n *z) {
  if (z->left && z->right)
    return;
  struct n *c = z->left ? z->left : z->right;
  struct n *p = z->up;
  if (c)
    c->up = p;
  if (!p)
    t->root = c;
  else if (p->left == z)
    p->left = c;
  else
    p->right = c;
  free(z);
}
void inline_6(struct t *t, struct n *z) {
  if (z->left || z->right)
    return;
  if (!z->up)
    t->root = NULL;
  else if (z->up->left == z)
    z->up->left = NULL;
  else
    z->up->right = NULL;
  free(z);
}
void inline_7(struct t *t, struct n *z) {
  if (z->left || z->right)
    return;
  struct n *p = z->up;
  if (!p)
    t->root = NULL;
  else if (p->left == z)
    p->left = NULL;
  else
    p->right = NULL;
  free(z);
}
void b2(struct t *t, struct n *z) {
  struct n *c = z->left;
  if (!c)
    c = z->right;
  if (!z->up)
    t->root = c;
  else if (z->up->left == z)
    z->up->left = c;
  else
    z->up->right = c;
// expected-error@+1 {{'z->right' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
}
void b3(struct t *t, struct n *z) {
  if (z->left || z->right)
    return;
  if (!z->up)
    t->root = NULL;
  else if (z->up->left == z)
    z->up->left = NULL;
  else
    z->up->right = NULL;
// expected-error@+1 {{returning while 'z' may still own its block [weavec-safe:owner-leak]}}
}
void b4(struct t *t, struct n *z) {
  if (!z->up)
    t->root = NULL;
  else if (z->up->left == z)
    z->up->left = NULL;
  else
    z->up->right = NULL;
// expected-error@+2 {{'z->left' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'z->right' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
}
void b5(struct t *t, struct n *z) {
  if (z->left || z->right)
    return;
  if (!z->up)
    t->root = NULL;
  else if (z->up->left == z)
    z->up->left = NULL;
  else
    z->up->right = NULL;
  free(z);
// expected-error@+1 {{'z' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  if (z->up)
    z->up->k = 1;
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
void h5(struct t *t, int key) {
  struct n *a = t->root;
  while (a && a->k != key)
    a = key < a->k ? a->left : a->right;
  if (!a || a->left)
    return;
  put(t, a, a->right);
  free(a);
}
void h6(struct t *t, int key) {
  struct n *a = t->root;
  while (a && a->k != key)
    a = key < a->k ? a->left : a->right;
  if (!a || a->left)
    return;
  put(t, a, NULL);
// expected-error@+1 {{'a->right' may still own its block when 'a' is released [weavec-safe:owner-leak]}}
  free(a);
}
void early(struct t *t, struct n *x) {
  if (!x->left || !x->right)
    return;
  struct n *a = min(x->right);
  a->left = x->left;
  put(t, a, a->right);
  a->left->up = a;
  a->right = x->right;
  if (a->right)
    a->right->up = a;
  put(t, x, a);
  free(x);
}
