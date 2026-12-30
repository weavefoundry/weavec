// RFC 0043 amendment 252: a function that replaces the table of a hash map
// releases the array of pointers and none of the nodes, which a borrow into
// one outlives; the address of a struct's first member is no such array.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct T {
  struct T *WEAVEC_OWNED next;
  int v;
} T;
typedef struct H {
  T * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(size) at;
  int size, n;
} H;
static T *WEAVEC_OWNED mk(int v) {
  T *t = calloc(1, sizeof *t);
  if (!t)
    abort();
  t->v = v;
  return t;
}
static int grow1(H *t) {
  int size = t->size * 2;
  T *WEAVEC_OWNED *s = calloc((size_t)size, sizeof *s);
  if (!s)
    return -1;
  for (int i = 0; i < t->size; i++)
    while (t->at[i]) {
      T *e = t->at[i];
      t->at[i] = e->next;
      T *WEAVEC_OWNED *to = &s[e->v % size];
      e->next = *to;
      *to = e;
    }
  free(t->at);
  t->at = s;
  t->size = size;
  return 0;
}
static int grow2(H *t) {
  int size = t->size * 2;
  T *WEAVEC_OWNED *s = calloc((size_t)size, sizeof *s);
  if (!s)
    return -1;
  for (int i = 0; i < t->size; i++)
    while (t->at[i]) {
      T *e = t->at[i];
      t->at[i] = e->next;
      int k = e->v % size;
      e->next = s[k];
      s[k] = e;
    }
  free(t->at);
  t->at = s;
  t->size = size;
  return 0;
}
static void put1(H *t, int v) {
  T *e = mk(v);
  T *WEAVEC_OWNED *p = &t->at[v % t->size];
  e->next = *p;
  *p = e;
}
static void put2(H *t, int v) {
  T *e = mk(v);
  int k = v % t->size;
  e->next = t->at[k];
  t->at[k] = e;
}
static const T *put3(H *t, int v) {
  T *e = mk(v);
  T *WEAVEC_OWNED *p = &t->at[v % t->size];
  e->next = *p;
  *p = e;
  return *p;
}
static const T *put4(H *t, int v) {
  T *e = mk(v);
  e->next = t->at[0];
  t->at[0] = e;
  return e;
}
static const T *put5(H *t, int v) {
  for (const T *e = t->at[0]; e; e = e->next)
    if (e->v == v)
      return e;
  put2(t, v);
  return t->at[v % t->size];
}
int a1(H *t) {
  T *e = t->at[0];
  grow1(t);
  return e ? e->v : 0;
}
int a2(H *t) {
  T *e = t->at[0];
  grow2(t);
  return e ? e->v : 0;
}
int a3(H *t) {
  T *e = t->at[0];
  put1(t, 3);
  return e ? e->v : 0;
}
int a4(H *t) {
  T *e = t->at[0];
  put2(t, 3);
  return e ? e->v : 0;
}
int a5(H *t) {
  T *e = t->at[0];
  put3(t, 3);
  return e ? e->v : 0;
}
int a6(H *t) {
  T *e = t->at[0];
  put4(t, 3);
  return e ? e->v : 0;
}
int a7(H *t) {
  const T *e = put4(t, 1);
  put4(t, 3);
  return e ? e->v : 0;
}
int a8(H *t) {
  const T *e = put5(t, 1);
  const T *f = put5(t, 3);
  return e->v + f->v;
}
typedef struct U {
  struct U *WEAVEC_OWNED next;
  int v;
} U;
typedef struct L {
  U *WEAVEC_OWNED first;
  int n;
} L;
typedef struct K {
  U * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(size) at;
  int size;
  L *WEAVEC_OWNED l;
} K;
static void rel(U * WEAVEC_OWNED * WEAVEC_OWNED p) { free(p); }
// expected-error@+1 {{argument 1 of 'rel' is an owner and '&h->l->first' is the address of an object, not a block to release [weavec-safe:owner-source]}}
static void r2(K *h) { rel(&h->l->first); }
static void r3(K *h) {
  U *WEAVEC_OWNED *p = &h->l->first;
// expected-error@+2 {{the address of a pointer field cannot leave a safe function [weavec-safe:field-address]}}
// expected-error@+1 {{'p' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
  free(p);
}
static void r4(K *h) {
// expected-error@+1 {{'h->l->first' may still own its block when 'h->l' is released [weavec-safe:owner-leak]}}
  free(h->l);
  h->l = NULL;
}
static void r5(K *h) {
  for (int i = 0; i < h->size; i++) {
    free(h->at[i]);
    h->at[i] = NULL;
  }
  free(h->at);
  h->at = NULL;
  h->size = 0;
}
static void r6(K *h) {
  U *WEAVEC_OWNED *s = calloc(4, sizeof *s);
  if (!s)
    return;
  for (int i = 0; i < h->size && i < 4; i++) {
    s[i] = h->at[i];
    h->at[i] = NULL;
  }
  free(h->at);
  h->at = s;
  h->size = 4;
}
int d5(K *h) {
  U *t = h->at[0];
  r5(h);
// expected-error@+1 {{'t' was taken from 'h' before the call to 'r5', which may release or replace what 'h' owns [weavec-safe:stale-borrow]}}
  return t->v;
}
int d5b(K *h) {
  L *t = h->l;
  r5(h);
  return t->n;
}
int d4(K *h) {
  L *t = h->l;
  r4(h);
// expected-error@+1 {{'t' was taken from 'h' before the call to 'r4', which may release or replace what 'h' owns [weavec-safe:stale-borrow]}}
  return t->n;
}
