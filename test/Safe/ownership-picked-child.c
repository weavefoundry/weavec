// RFC 0043 amendments 278 to 280: a node with a pointer to its parent leaves
// its tree: which child goes where it was, what the function gives as an
// owner by a ?:, a parameter that is assigned, and a node with two names.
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
static struct n *min(struct n *x) {
  while (x->left)
    x = x->left;
  return x;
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
void m1(struct t *t, struct n *x) {
  if (x->left || x->right) {
    x = NULL;
    return;
  }
  put(t, x, NULL);
  free(x);
}
void m2(struct t *t, struct n *x) {
  if (x->left || x->right)
    return;
  put(t, x, NULL);
  free(x);
  x = NULL;
}
static void r2(struct t *t, struct n *z) {
  struct n *y = z;
  put(t, y, y->left);
  if (y->right)
    abort();
  free(y);
}
static void r3(struct t *t, struct n *z) {
  if (z->left)
    z = min(z);
  put(t, z, z->left);
  if (z->right)
    abort();
  free(z);
}
static void r5(struct t *t, struct n *z) {
  if (z->left)
    z = min(z);
  if (z->left || z->right)
    return;
  put(t, z, NULL);
  free(z);
}
static void r6(struct t *t, struct n *z) {
  while (z->left)
    z = z->left;
  if (z->right)
    return;
  put(t, z, NULL);
  free(z);
}
static void r7(struct t *t, struct n *z) {
  while (z->left)
    z = z->left;
  struct n *r = z->right;
  put(t, z, r);
  free(z);
}
int r8(struct t *t, struct n *z) {
  struct n *y = z;
  put(t, y, y->left);
  if (y->right)
    abort();
  free(y);
// expected-error@+1 {{'z' points into what 'y' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return z->k;
}
void r9(struct t *t, struct n *z) {
  struct n *y = z;
  put(t, y, y->left);
  if (y->right)
    abort();
  put(t, z, NULL);
  free(y);
// expected-error@+1 {{returning while 'z' may still own its block [weavec-safe:owner-leak]}}
}
void r10(struct t *t, struct n *z) {
  struct n *y = z;
  put(t, y, y->left);
// expected-error@+1 {{'y->right' may still own its block when 'y' is released [weavec-safe:owner-leak]}}
  free(y);
}
void r11(struct t *t, struct n *z, struct n *w) {
  struct n *y = z;
  put(t, w, y->left);
// expected-error@+2 {{'w->left' may still own its block when 'w' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'w->right' may still own its block when 'w' is released [weavec-safe:owner-leak]}}
  free(w);
// expected-error@+1 {{'z->left' is left moved when 'r11' returns [weavec-safe:owner-moved]}}
}
