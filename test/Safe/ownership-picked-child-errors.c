// RFC 0043 amendments 278 to 280: deletions from a tree that lose a subtree,
// release a node that the tree still has, or read a node that was released.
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
int a1(struct t *t) {
  struct n *z = t->root;
  if (!z)
    return 0;
  k1(t, z);
// expected-error@+1 {{'z' was taken from 't' before the call to 'k1', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return z->k;
}
int a2(struct t *t) {
  struct n *z = t->root;
  if (!z || !z->left)
    return 0;
  struct n *l = z->left;
  k1(t, z);
// expected-error@+1 {{'l' was taken from 't' before the call to 'k1', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return l->k;
}
int a3(struct t *t, struct n *z0) {
  struct n *z = z0;
  struct n *c = z->left ? z->left : z->right;
  put(t, z, c);
// expected-error@+2 {{'z->left' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'z->right' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
// expected-error@+3 {{'z0' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
// expected-error@+2 {{'z0->left' is left moved when 'a3' returns [weavec-safe:owner-moved]}}
// expected-error@+1 {{'z0->right' is left moved when 'a3' returns [weavec-safe:owner-moved]}}
  return z0->k;
}
int a4(struct t *t, struct n *z0) {
  struct n *z = z0;
  struct n *c = z->left ? z->left : z->right;
  put(t, z, c);
// expected-error@+2 {{'z->left' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'z->right' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
// expected-error@+3 {{'z0' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
// expected-error@+2 {{'z0->left' is left moved when 'a4' returns [weavec-safe:owner-moved]}}
// expected-error@+1 {{'z0->right' is left moved when 'a4' returns [weavec-safe:owner-moved]}}
  return z0->left ? 1 : 0;
}
void a5(struct t *t, struct n *z) {
  struct n *c = z->left ? z->left : z->right;
  put(t, z, c);
// expected-error@+1 {{'z->left' is used after it may have been moved into 'c' [weavec-safe:owner-moved]}}
  free(z->left);
// expected-error@+1 {{'z->right' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
}
void a6(struct t *t, struct n *z) {
  struct n *l = z->left, *r = z->right;
  struct n *c = l ? l : r;
  put(t, z, c);
// expected-error@+1 {{'c' is given up again after it was moved to 'put' [weavec-safe:owner-moved]}}
  free(c);
  free(z);
}
void a7(struct t *t, struct n *z) {
  struct n *l = z->left, *r = z->right;
  struct n *c = l ? l : r;
// expected-error@+1 {{'c' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  put(t, z, c);
// expected-error@+1 {{'z->right' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
// expected-error@+1 {{'l' is given up again after it was moved into 'c' [weavec-safe:owner-moved]}}
  free(l);
}
void a8(struct t *t, struct n *z) {
  struct n *l = z->left, *r = z->right;
  put(t, z, l ? l : r);
  free(z);
// expected-error@+1 {{'r' is used after it may have been moved to 'put' [weavec-safe:owner-moved]}}
  free(r);
}
void a9(struct t *t, struct n *z, struct n *w) {
  struct n *c = z->left ? z->left : z->right;
  put(t, w, c);
// expected-error@+1 {{'z' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
  free(z);
// expected-error@+3 {{returning while 'w' may still own its block [weavec-safe:owner-leak]}}
// expected-error@+2 {{'z->left' is left moved when 'a9' returns [weavec-safe:owner-moved]}}
// expected-error@+1 {{'z->right' is left moved when 'a9' returns [weavec-safe:owner-moved]}}
}
void a10(struct t *t, struct n *z) {
  if (z->left)
    put(t, z, z->left);
  else
    put(t, z, NULL);
// expected-error@+1 {{'z->right' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
}
int a11(struct t *t, struct n *z) {
  struct n *c = z->left ? z->left : z->right;
  put(t, z, c);
// expected-error@+1 {{'z->right' is used after it may have been moved into 'c' [weavec-safe:owner-moved]}}
  int k = z->right ? z->right->k : 0;
  free(z);
  return k;
}
void a12(struct t *t, struct n *z) {
  struct n *c = z->left ? z->left : z->right;
  put(t, z, c);
// expected-error@+1 {{'c' is given up again after it was moved to 'put' [weavec-safe:owner-moved]}}
  put(t, z, c);
  free(z);
}
void a13(struct t *t, struct n *z) {
  struct n *l = z->left, *r = z->right;
  struct n *c = l ? r : l;
// expected-error@+1 {{'c' is given up and only borrows 'l ? r : l' [weavec-safe:owner-source]}}
  put(t, z, c);
// expected-error@+2 {{'z->left' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'z->right' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
}
int b1(struct t *t, struct n *z) {
  if (z->left && z->right) {
    struct n *y = min(z->right);
    z->k = y->k;
    z = y;
  }
  struct n *c = z->left ? z->left : z->right;
  put(t, z, c);
  free(z);
// expected-error@+1 {{'z' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  return z->k;
}
int b2(struct t *t, struct n *z) {
  struct n *o = z;
  if (z->left && z->right) {
    struct n *y = min(z->right);
    z->k = y->k;
    z = y;
  }
  struct n *c = z->left ? z->left : z->right;
  put(t, z, c);
  free(z);
// expected-error@+1 {{'o' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return o->k;
}
int b3(struct t *t, struct n *z) {
  struct n *y = z;
  if (z->left && z->right) {
    y = min(z->right);
    z->k = y->k;
  }
  struct n *c = y->left ? y->left : y->right;
  put(t, y, c);
  free(y);
// expected-error@+1 {{'z' points into what 'y' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return z->k;
}
void b4(struct t *t, struct n *z) {
  struct n *y = z->left ? z->left : z;
  put(t, z, NULL);
// expected-error@+2 {{'z->left' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'z->right' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
// expected-error@+1 {{'y' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  y->k = 1;
}
void b5(struct t *t, struct n *z) {
  if (z->left && z->right)
    z = min(z->right);
  put(t, z, z->right);
// expected-error@+1 {{'z->left' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
}
void b6(struct t *t, struct n *z) {
  while (z->left) {
    struct n *l = z->left;
// expected-error@+1 {{'put' takes the block of 'z' out of the place that owns it, and nothing here owns it then [weavec-safe:owner-leak]}}
    put(t, z, z->right);
// expected-error@+1 {{'z' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
    free(z);
// expected-error@+1 {{'l' points into what 'z->right' owned before it was moved to 'put' [weavec-safe:stale-borrow]}}
    z = l;
  }
}
void c5(struct t *t, struct n *z) {
  if (z->left && z->right) {
    struct n *y = min(z->right);
    z->k = y->k;
    z = y;
  }
  struct n *c = z->left ? z->left : z->right;
  put(t, z, c);
  free(z);
}
int d1(struct t *t) {
  struct n *z = t->root;
  if (!z)
    return 0;
  c5(t, z);
// expected-error@+1 {{'z' was taken from 't' before the call to 'c5', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return z->k;
}
int d2(struct t *t) {
  struct n *z = t->root;
  if (!z || !z->right)
    return 0;
  struct n *r = z->right;
  c5(t, z);
// expected-error@+1 {{'r' was taken from 't' before the call to 'c5', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return r->k;
}
int d3(struct t *t, struct n *z) {
  c5(t, z);
// expected-error@+1 {{'z' is used after it was released by 'c5' [weavec-safe:stale-borrow]}}
  return z->k;
}
int d4(struct t *t) {
  struct n *WEAVEC_OWNED z = calloc(1, sizeof *z);
  if (!z)
    return 0;
  c5(t, z);
  int k = z->k;
// expected-error@+2 {{'z->left' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'z->right' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
  return k;
}
void d5(struct t *t, struct n *z) {
  c5(t, z);
// expected-error@+1 {{'z' is used after it was released by 'c5' [weavec-safe:stale-borrow]}}
  c5(t, z);
}
static void r1(struct t *t, struct n *z) {
  put(t, z, z->left);
  if (z->right)
    abort();
  free(z);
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
static void r4(struct t *t, struct n *z) {
  struct n *y = z;
  if (z->left)
    y = min(z);
  put(t, y, y->left);
  if (y->right)
    abort();
  free(y);
}
int s1(struct t *t, struct n *z) {
  r1(t, z);
// expected-error@+1 {{'z' is used after it was released by 'r1' [weavec-safe:stale-borrow]}}
  return z->k;
}
int s2(struct t *t, struct n *z) {
  r2(t, z);
// expected-error@+1 {{'z' is used after it was released by 'r2' [weavec-safe:stale-borrow]}}
  return z->k;
}
int s3(struct t *t, struct n *z) {
  r3(t, z);
// expected-error@+1 {{'z' is used after it was released by 'r3' [weavec-safe:stale-borrow]}}
  return z->k;
}
int s4(struct t *t, struct n *z) {
  r4(t, z);
// expected-error@+1 {{'z' is used after it was released by 'r4' [weavec-safe:stale-borrow]}}
  return z->k;
}
