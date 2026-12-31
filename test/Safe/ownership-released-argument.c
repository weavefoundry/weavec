// RFC 0043 amendment 279: a function releases its parameter by another name,
// and what points to the block, here and in a caller, is no use any more.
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
int b1(struct t *t, struct n *z0) {
  struct n *z = z0;
  put(t, z, NULL);
  if (z->right || z->left)
    abort();
  free(z);
// expected-error@+1 {{'z0' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return z0->k;
}
int b2(struct t *t, struct n *z) {
  struct n *y = z;
  put(t, z, NULL);
  if (z->right || z->left)
    abort();
  free(z);
// expected-error@+1 {{'y' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return y->k;
}
int b3(struct t *t, struct n *z) {
  int *k = &z->k;
  put(t, z, NULL);
  if (z->right || z->left)
    abort();
  free(z);
// expected-error@+1 {{'k' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return *k;
}
int c1(struct t *t, struct n *z) {
  struct n *y = z;
  struct n *c = z->left ? z->left : z->right;
  if (c)
    c->up = z->up;
  if (z->up == NULL)
    t->root = c;
  else if (z == z->up->left)
    z->up->left = c;
  else
    z->up->right = c;
  free(z);
// expected-error@+1 {{'y' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return y->k;
}
int c2(struct t *t) {
  struct n *z = t->root;
  if (!z)
    return 0;
  struct n *y = z;
  put(t, z, NULL);
  if (z->right || z->left)
    abort();
  free(z);
// expected-error@+1 {{'y' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return y->k;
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
int e1(struct t *t, struct n *z) {
  k1(t, z);
// expected-error@+1 {{'z' is used after it was released by 'k1' [weavec-safe:stale-borrow]}}
  return z->k;
}
int e2(struct t *t, struct n *z) {
  k2(t, z);
// expected-error@+1 {{'z' is used after it was released by 'k2' [weavec-safe:stale-borrow]}}
  return z->k;
}
int e3(struct t *t, struct n *z) {
  j5(t, z);
// expected-error@+1 {{'z' is used after it was released by 'j5' [weavec-safe:stale-borrow]}}
  return z->k;
}
int b1d(struct t *t, struct n *z) {
  struct n *y = (struct n *)(void *)z;
  put(t, z, NULL);
  if (z->right || z->left)
    abort();
  free(z);
// expected-error@+1 {{'y' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return y->k;
}
int b2d(struct t *t, struct n *z) {
  struct n *p = z->up;
  put(t, z, NULL);
  if (z->right || z->left)
    abort();
  free(z);
  return p ? p->k : 0;
}
int b3d(struct t *t, struct n *z, int i) {
  struct n *p = i ? z : t->root;
  if (!p)
    return 0;
  put(t, z, NULL);
  if (z->right || z->left)
    abort();
  free(z);
// expected-error@+1 {{'p' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return p->k;
}
int b4(struct t *t, struct n *z) {
  int *p = &z->k + 0;
  put(t, z, NULL);
  if (z->right || z->left)
    abort();
  free(z);
// expected-error@+1 {{'p' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return *p;
}
