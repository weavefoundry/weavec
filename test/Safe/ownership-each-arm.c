// RFC 0043 amendment 269: each value of a '?:' that a local borrows is what
// it was in its own arm, 'v = found ? found->value : add(t, key)'.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct N {
  int v;
  struct N *WEAVEC_OWNED l;
} N;
typedef struct {
  N *WEAVEC_OWNED root, *WEAVEC_OWNED spare;
  int n;
} T;
static N *WEAVEC_OWNED mk(int v) {
  N *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->v = v;
  return n;
}
static void drop(N *WEAVEC_OWNED n) {
  if (n) {
    drop(n->l);
    free(n);
  }
}
static N *reset(T *t) {
  drop(t->root);
  t->root = mk(1);
  return t->root;
}
static N *cutspare(T *t) {
  drop(t->spare);
  t->spare = NULL;
  return t->root;
}
int a1(T *t, int k) {
  N *r = t->root;
  if (!r)
    return 0;
  N *v = k ? r : reset(t);
  return v->v;
}
int a2(T *t, int k) {
  N *r = t->root;
  if (!r)
    return 0;
  N *v = k ? r : reset(t);
// expected-error@+1 {{'r' was taken from 't' before the call to 'reset', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return r->v;
}
int a3(T *t, int k) {
  N *r = t->root;
  if (!r)
    return 0;
  N *v = k ? reset(t) : r;
  return v->v;
}
int a4(T *t, int k) {
  N *r = t->root;
  if (!r)
    return 0;
// expected-error@+1 {{'r' was taken from 't' before the call to 'reset', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  N *v = (reset(t), k) ? r : t->root;
  return v ? v->v : 0;
}
int a5(T *t, int k) {
  N *r = t->root;
  if (!r)
    return 0;
  N *v;
  v = k ? r : reset(t);
  if (k)
    return r->v;
  return v->v;
}
int a6(T *t, int k) {
  N *r = t->root;
  if (!r)
    return 0;
// expected-error@+1 {{'r' was taken from 't' before the call to 'reset', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  N *v = k ? (reset(t), r) : t->root;
  return v->v;
}
int a7(T *t, int k) {
  N *r = t->root, *s = t->spare;
  if (!r || !s)
    return 0;
  N *v = k ? s : cutspare(t);
  return v->v;
}
int a8(T *t, int k) {
  N *r = t->root, *s = t->spare;
  if (!r || !s)
    return 0;
  N *v = k ? s : cutspare(t);
// expected-error@+1 {{'s' was taken from 't' before the call to 'cutspare', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return s->v;
}
int a9(T *t, int k, int j) {
  N *r = t->root;
  if (!r)
    return 0;
  N *v = k ? r : j ? reset(t) : t->spare;
  return v ? v->v : 0;
}
int a10(T *t, int k) {
  N *r = t->root;
  if (!r)
    return 0;
  N *v = k ? r : reset(t);
  reset(t);
// expected-error@+1 {{'v' was taken from 't' before the call to 'reset', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return v->v;
}
int a11(T *t, int n) {
  N *v = t->root;
  for (int i = 0; i < n; i++)
    v = i & 1 ? v : reset(t);
  return v ? v->v : 0;
}
int a12(T *t, int n) {
  N *v = t->root, *w = v;
  for (int i = 0; i < n; i++) {
// expected-error@+1 {{'w' was taken from 't' before the call to 'reset', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
    v = i & 1 ? w : reset(t);
  }
  return v ? v->v : 0;
}
int a13(T *t, int k) {
  N *r = t->root;
  if (!r)
    return 0;
// expected-error@+1 {{'r' was taken from 't' before the call to 'reset', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  N *v = k ? r : reset(t), *w = r;
  return w->v;
}
int a16(T *t, int k) {
  N *r = t->root;
  if (r) {
    N *v = k ? r->l : NULL;
    if (!v)
      v = reset(t);
    return v->v;
  }
  return 0;
}
