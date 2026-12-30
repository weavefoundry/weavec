// Amendment 259: the block of a place is replaced by what a function made of
// what it owned: 'h->root = merge(top->l, top->r); free(top);'.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct n {
  int k;
  struct n *WEAVEC_OWNED l;
  struct n *WEAVEC_OWNED r;
} n;
typedef struct {
  n *WEAVEC_OWNED root;
} m;
static n *WEAVEC_OWNED merge(n *WEAVEC_OWNED a, n *WEAVEC_OWNED b) {
  if (!a)
    return b;
  if (!b)
    return a;
  if (b->k < a->k) {
    n *t = a;
    a = b;
    b = t;
  }
  a->r = merge(a->r, b);
  return a;
}
static n *WEAVEC_OWNED same(n *WEAVEC_OWNED a) {
  if (a)
    a->k++;
  return a;
}
n *WEAVEC_OWNED ext(n *WEAVEC_OWNED a);
static int a1(m *h) {
  n *t = h->root;
  if (!t)
    return 0;
  h->root = merge(t->l, t->r);
  free(t);
  return 1;
}
static int a2(m *h) {
  n *t = h->root;
  if (!t)
    return 0;
  h->root = same(t->l);
  t->l = NULL;
// expected-error@+1 {{'t->r' may still own its block when 't' is released [weavec-safe:owner-leak]}}
  free(t);
  return 1;
}
static int a3(m *h) {
  n *t = h->root;
  if (!t || t->r)
    return 0;
  h->root = same(t->l);
  t->l = NULL;
  free(t);
  return 1;
}
static int a4(m *h) {
  n *t = h->root;
  if (!t || t->r)
    return 0;
  h->root = ext(t->l);
  t->l = NULL;
  free(t);
  return 1;
}
static int a5(m *h) {
  n *t = h->root;
  if (!t || t->r)
    return 0;
  n *x = t->l;
  t->l = NULL;
  h->root = same(x);
  free(t);
  return 1;
}
static int a6(m *h) {
  n *t = h->root;
  if (!t || t->r)
    return 0;
  n *x = same(t->l);
  t->l = NULL;
  h->root = x;
  free(t);
  return 1;
}
static int a7(m *h) {
  n *t = h->root;
  if (!t || t->r)
    return 0;
  h->root = t->l;
  t->l = NULL;
  free(t);
  return 1;
}
static int a8(m *h) {
  n *t = h->root;
  if (!t || t->r)
    return 0;
  h->root = same(t);
// expected-error@+1 {{'t' is given up again after it was moved to 'same' [weavec-safe:owner-moved]}}
  free(t);
  return 1;
}
static int a9(m *h) {
  n *t = h->root;
  if (!t)
    return 0;
// expected-error@+1 {{'h->root' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  h->root = merge(t->l, t->r);
  return 1;
}
static n *WEAVEC_OWNED wrap(n *WEAVEC_OWNED a) {
  n *w = calloc(1, sizeof *w);
  if (!w)
    abort();
  w->l = a;
  return w;
}
static int b1(m *h) {
  n *t = h->root;
  if (!t)
    return 0;
  h->root = wrap(h->root);
// expected-error@+2 {{'t' points into what 'h->root' owned before it was moved to 'wrap' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'t' is given up while 'h->root' still owns its block [weavec-safe:owner-moved]}}
  free(t);
  return 1;
}
static int b2(m *h) {
  n *t = h->root;
  if (!t)
    return 0;
  h->root = wrap(wrap(t->l));
  t->l = NULL;
// expected-error@+1 {{'t->r' may still own its block when 't' is released [weavec-safe:owner-leak]}}
  free(t);
  return 1;
}
static int b3(m *h) {
  n *t = h->root;
  if (!t || !t->l)
    return 0;
  n *u = t->l;
  t->l = same(u->l);
  u->l = NULL;
// expected-error@+2 {{'u->r->l' may still own its block when 'u->r' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'u->r->r' may still own its block when 'u->r' is released [weavec-safe:owner-leak]}}
  free(u->r);
  free(u);
  return 1;
}
static int b4(m *h) {
  n *t = h->root;
  if (!t || !t->l || t->l->r)
    return 0;
  n *u = t->l;
  t->l = same(u->l);
  free(u);
  return 1;
}
static int b5(m *h, n *WEAVEC_OWNED x) {
  n *t = h->root;
  h->root = same(x);
  if (t) {
// expected-error@+1 {{the result of 'merge' owns a block and is not kept in an owner [weavec-safe:owner-leak]}}
    merge(t->l, t->r);
    free(t);
  }
  return 1;
}
static int b6(m *h) {
  n *t = h->root;
  if (!t || t->r || !t->l)
    return 0;
  n *u = t->l;
  h->root = wrap(t->l);
// expected-error@+1 {{'u' points into what 'h->root->l' owned before it was moved to 'wrap' [weavec-safe:stale-borrow]}}
  u->k = t->k;
  free(t);
  return 1;
}
static int b7(m *h) {
  n *t = h->root;
  if (!t || t->r || !t->l)
    return 0;
  n *u = t->l;
  h->root = merge(t->l, NULL);
  free(t);
// expected-error@+1 {{'u' points into what 'h->root->l' owned before it was moved to 'merge' [weavec-safe:stale-borrow]}}
  u->k = 1;
  return 1;
}
static int b8(m *h) {
  n *t = h->root;
  if (!t || t->r || !t->l)
    return 0;
  h->root = same(t->l);
// expected-error@+1 {{'t->l' is used after it was moved to 'same' [weavec-safe:owner-moved]}}
  free(t->l);
  free(t);
  return 1;
}
