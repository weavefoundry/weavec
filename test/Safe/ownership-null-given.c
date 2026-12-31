// RFC 0043 amendment 270: what a function releases, and changes, where a call
// gives it a null pointer: what stands under 'if (p)' does not run, and
// 'realloc(p, n)' releases nothing.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct N {
  int v;
  struct N *WEAVEC_OWNED l;
} N;
typedef struct {
  N *WEAVEC_OWNED root;
  char *WEAVEC_OWNED name;
  N *last;
  int n;
} T;
static void drop(N *WEAVEC_OWNED n) {
  if (n) {
    drop(n->l);
    free(n);
  }
}
static void cut(T *t) {
  drop(t->root);
  t->root = NULL;
}
static void f1(T *t, N *p) {
  if (p)
    cut(t);
}
static void f2(T *t, N *p) {
  if (!p)
    cut(t);
}
static void f3(T *t, N *p) {
  p = t->root;
  if (p)
    cut(t);
}
static void f4(T *t, N *p) {
  if (p == NULL)
    return;
  cut(t);
}
static void f5(T *t, N *p) {
  if (NULL != p && p->v)
    cut(t);
}
static void f6(T *t, N *p) {
  for (int i = 0; i < 2; i++) {
    if (p)
      cut(t);
    p = t->last;
  }
}
static void set(N **p, N *q) { *p = q; }
static void f7(T *t, N *p) {
  set(&p, t->last);
  if (p)
    cut(t);
}
static void f8(T *t, const char *s) { f1(t, s ? t->last : NULL); }
static void f9(T *t, N *p) { f1(t, p); }
static void f10(T *t, N *p) {
  if (t->n)
    goto in;
  if (p) {
  in:
    cut(t);
  }
}
static void f12(T *t, N *p, N *q) {
  if (p || q)
    cut(t);
}
static void f13(T *t, N *p) { p ? cut(t) : (void)0; }
static void f14(T *t, N *p) {
  if (t->n && t->n > 1) {
    p = t->last;
  }
  if (p)
    cut(t);
}
int u1(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  f1(t, NULL);
  return r->v;
}
int u2(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  f2(t, NULL);
// expected-error@+1 {{'r' was taken from 't' before the call to 'f2', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return r->v;
}
int u3(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  f3(t, NULL);
// expected-error@+1 {{'r' was taken from 't' before the call to 'f3', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return r->v;
}
int u4(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  f4(t, NULL);
  return r->v;
}
int u5(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  f5(t, 0);
  return r->v;
}
int u6(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  f6(t, NULL);
// expected-error@+1 {{'r' was taken from 't' before the call to 'f6', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return r->v;
}
int u7(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  f7(t, NULL);
// expected-error@+1 {{'r' was taken from 't' before the call to 'f7', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return r->v;
}
int u8(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  f8(t, NULL);
// expected-error@+1 {{'r' was taken from 't' before the call to 'f8', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return r->v;
}
int u9(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  f9(t, (N *)0);
  return r->v;
}
int u10(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  f10(t, NULL);
// expected-error@+1 {{'r' was taken from 't' before the call to 'f10', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return r->v;
}
int u12(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  f12(t, NULL, NULL);
  return r->v;
}
int u13(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  f12(t, NULL, t->last);
// expected-error@+1 {{'r' was taken from 't' before the call to 'f12', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return r->v;
}
int u14(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  f13(t, NULL);
  return r->v;
}
int u15(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  f14(t, NULL);
// expected-error@+1 {{'r' was taken from 't' before the call to 'f14', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return r->v;
}
int u16(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  f1(t, t->last);
// expected-error@+1 {{'r' was taken from 't' before the call to 'f1', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return r->v;
}
int u17(T *t, int k) {
  N *r = t->root;
  if (!r)
    return 0;
  f1(t, k ? NULL : t->last);
// expected-error@+1 {{'r' was taken from 't' before the call to 'f1', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return r->v;
}
static void *WEAVEC_OWNED grow(void *WEAVEC_OWNED p, size_t n) {
  p = realloc(p, n);
  if (!p)
    abort();
  return p;
}
static void name(T *t, size_t n) {
  char *s = grow(NULL, n);
  memset(s, 0, n);
  free(t->name);
  t->name = s;
}
static void name2(T *t, size_t n) { t->name = grow(t->name, n); }
int v1(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  name(t, 3);
  return r->v;
}
int v2(T *t) {
  N *r = t->root;
  if (!r)
    return 0;
  name2(t, 3);
  return r->v;
}
int v3(T *t) {
  char *s = t->name;
  if (!s)
    return 0;
  name(t, 3);
// expected-error@+1 {{'s' was taken from 't' before the call to 'name', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return s[0];
}
int v4(T *t) {
  char *s = t->name;
  if (!s)
    return 0;
  name2(t, 3);
// expected-error@+1 {{'s' was taken from 't' before the call to 'name2', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return s[0];
}
