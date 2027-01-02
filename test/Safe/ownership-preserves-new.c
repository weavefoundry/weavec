// Functions that preserve what is below their arguments and return new blocks
// with shares of them (RFC 0066, amendment 11).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct t {
  int WEAVEC_REFCOUNT refs;
  struct t *WEAVEC_OWNED left, *WEAVEC_OWNED right;
  float *WEAVEC_OWNED data;
} t;
static void unref(t *WEAVEC_OWNED x) {
  if (!x || --x->refs > 0)
    return;
  unref(x->left);
  unref(x->right);
  free(x->data);
  free(x);
}
static t *WEAVEC_OWNED ref(t *x) {
  if (x)
    x->refs++;
  return x;
}
static t *WEAVEC_OWNED new2(size_t n) {
  t *x = calloc(1, sizeof *x);
  if (!x)
    return NULL;
  x->refs = 1;
  x->data = calloc(n, sizeof *x->data);
  if (!x->data) {
    unref(x);
    return NULL;
  }
  return x;
}
static t *WEAVEC_OWNED res(size_t n, t *a, t *b) {
  t *x = new2(n);
  if (!x)
    return NULL;
  x->left = ref(a);
  x->right = ref(b);
  return x;
}
static t *WEAVEC_OWNED steal(t *a) {
  t *x = new2(1);
  if (!x)
    return NULL;
  x->left = a->left;
  a->left = NULL;
  return x;
}
static t *WEAVEC_OWNED takes(t *a) {
  t *l = a->left;
  a->left = NULL;
  return l;
}
t *WEAVEC_OWNED a1(t *WEAVEC_PRESERVES a) { return res(3, a, NULL); }
t *WEAVEC_OWNED a2(t *WEAVEC_PRESERVES a, t *WEAVEC_PRESERVES b) {
  t *x = res(3, a, b);
  if (!x)
    return NULL;
  x->refs = 1;
  return x;
}
t *WEAVEC_OWNED a3(t *WEAVEC_PRESERVES a) { return ref(a); }
t *WEAVEC_OWNED a4(t *WEAVEC_PRESERVES a) {
  t *x = new2(1);
  if (!x)
    return NULL;
  a->refs++;
  x->left = a;
  return x;
}
// expected-error@+1 {{'a' is WEAVEC_PRESERVES, and 'b1' returns, as an owner, a block that 'a' may own [weavec-safe:owner-path]}}
t *WEAVEC_OWNED b1(t *WEAVEC_PRESERVES a) { return steal(a); }
// expected-error@+1 {{'a' is WEAVEC_PRESERVES, and 'b2' returns, as an owner, a block that 'a' may own [weavec-safe:owner-path]}}
t *WEAVEC_OWNED b2(t *WEAVEC_PRESERVES a) { return takes(a); }
// expected-error@+1 {{'a' is WEAVEC_PRESERVES, and 'b3' returns, as an owner, a block that 'a' may own [weavec-safe:owner-path]}}
t *WEAVEC_OWNED b3(t *WEAVEC_PRESERVES a) {
  t *x = new2(1);
  if (!x)
    return NULL;
  x->left = takes(a);
  return x;
}
t *WEAVEC_OWNED b4(t *WEAVEC_PRESERVES a) {
  t *x = new2(1);
  if (!x)
    return NULL;
  x->left = ref(a);
// expected-error@+1 {{'x->left->left' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  x->left->left = NULL;
  return x;
}
t *WEAVEC_OWNED b5(t *WEAVEC_PRESERVES a) {
  t *x = res(1, a, NULL);
  if (!x)
    return NULL;
// expected-error@+1 {{'a' is WEAVEC_PRESERVES, and 'b5' releases a 'float' that 'a' may own [weavec-safe:owner-path]}}
  free(x->left->data);
  x->left->data = NULL;
  return x;
}
int c1(t *a) {
  t *l = a->left;
  if (!l)
    return 0;
  t *x = a2(a, a);
  unref(x);
  return l->refs;
}
