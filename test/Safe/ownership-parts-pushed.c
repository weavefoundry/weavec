// RFC 0043 amendment 251: what points to a part of a node stays when a
// function stores the node below what it is given, where that releases
// nothing the pointer may point to, and the part goes neither to a global nor
// to the caller.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct N {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(4) name;
  int v;
} N;
typedef struct L {
  N * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n;
  int cap;
} L;
static N *WEAVEC_OWNED mk(int v);
static void drop(N *WEAVEC_OWNED n);
static void push(L *l, N *WEAVEC_OWNED n);
static N *WEAVEC_OWNED pop(L *l);
static N *WEAVEC_OWNED pop2(L *l);
static N *WEAVEC_OWNED take(L *l, int i);
static N *WEAVEC_OWNED swap_out(L *l, int i);
static void del(L *l, int i);
static N *get(L *l, int i);
static int maybe(L *l, N *WEAVEC_OWNED n);
static void clear(L *WEAVEC_DROPS l);
static void trunc_(L *l, int n);
static void move1(L *l, L *o);
static void setname(N *n, int c);
static int sum(const L *l);
static N *WEAVEC_OWNED mk(int v) {
  N *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->v = v;
  return n;
}
static void drop(N *WEAVEC_OWNED n) {
  if (!n)
    return;
  free(n->name);
  free(n);
}
static void push(L *l, N *WEAVEC_OWNED n) {
  if (l->n == l->cap) {
    int c = l->cap ? l->cap * 2 : 2;
    N *WEAVEC_OWNED *p = realloc(l->at, (size_t)c * sizeof *p);
    if (!p)
      abort();
    for (int i = l->n; i < c; i++)
      p[i] = NULL;
    l->at = p;
    l->cap = c;
  }
  l->at[l->n++] = n;
}
static N *WEAVEC_OWNED pop(L *l) {
  if (l->n == 0)
    return NULL;
  return l->at[--l->n];
}
static N *WEAVEC_OWNED pop2(L *l) {
  if (l->n == 0)
    return NULL;
  l->n--;
  N *x = l->at[l->n];
  return x;
}
static N *WEAVEC_OWNED take(L *l, int i) {
  if (i < 0 || i >= l->n)
    return NULL;
  N *x = l->at[i];
  for (int j = i; j + 1 < l->n; j++)
    l->at[j] = l->at[j + 1];
  l->at[--l->n] = NULL;
  return x;
}
static N *WEAVEC_OWNED swap_out(L *l, int i) {
  if (i < 0 || i >= l->n)
    return NULL;
  N *x = l->at[i];
  l->n--;
  l->at[i] = l->at[l->n];
  l->at[l->n] = NULL;
  return x;
}
static void del(L *l, int i) {
  if (i < 0 || i >= l->n)
    return;
  drop(l->at[i]);
  memmove(&l->at[i], &l->at[i + 1], (size_t)(l->n - i - 1) * sizeof *l->at);
  l->n--;
  l->at[l->n] = NULL;
}
static N *get(L *l, int i) { return i >= 0 && i < l->n ? l->at[i] : NULL; }
static int maybe(L *l, N *WEAVEC_OWNED n) {
  if (l->n > 2) {
    drop(n);
    return -1;
  }
  push(l, n);
  return 0;
}
static void clear(L *WEAVEC_DROPS l) {
  while (l->n > 0)
    drop(pop(l));
  free(l->at);
  l->at = NULL;
  l->cap = 0;
}
static void trunc_(L *l, int n) {
  while (l->n > n) {
    l->n--;
    drop(l->at[l->n]);
  }
}
static void move1(L *l, L *o) {
  if (l->n)
    push(o, pop(l));
}
static void setname(N *n, int c) {
  free(n->name);
  n->name = malloc(4);
  if (!n->name)
    abort();
  n->name[0] = (char)c;
}
static int sum(const L *l) {
  int s = 0;
  for (int i = 0; i < l->n; i++)
    s += l->at[i] ? l->at[i]->v : 100;
  return s;
}
int a1(L *l) {
  N *m = mk(1);
  setname(m, 65);
  char *s = m->name;
  push(l, m);
  return s ? s[0] : 0;
}
int a2(L *l) {
  N *m = mk(1);
  setname(m, 65);
  char *s = m->name;
  push(l, m);
  drop(pop(l));
// expected-error@+1 {{'s' was taken from 'l' before the call to 'pop', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return s ? s[0] : 0;
}
int a3(L *l) {
  N *m = mk(1);
  setname(m, 65);
  char *s = m->name;
  push(l, m);
  clear(l);
// expected-error@+1 {{'s' was taken from 'l' before the call to 'clear', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return s ? s[0] : 0;
}
int a4(L *l) {
  N *m = mk(1);
  setname(m, 65);
  char *s = m->name;
  push(l, m);
  setname(m, 66);
// expected-error@+1 {{'s' may point into what 'm' owned before the call to 'setname', which may release or replace it [weavec-safe:stale-borrow]}}
  return s ? s[0] : 0;
}
int a5(L *l) {
  N *m = mk(1);
  setname(m, 65);
  char *s = m->name;
  maybe(l, m);
// expected-error@+1 {{'s' points into what 'm' owned before it was moved to 'maybe' [weavec-safe:stale-borrow]}}
  return s ? s[0] : 0;
}
static void push5(L *l, N *WEAVEC_OWNED n) {
  free(n->name);
  n->name = NULL;
  if (l->n < l->cap)
    l->at[l->n++] = n;
  else
    abort();
}
int a6(L *l) {
  N *m = mk(1);
  setname(m, 65);
  char *s = m->name;
  push5(l, m);
// expected-error@+1 {{'s' points into what 'm' owned before it was moved to 'push5' [weavec-safe:stale-borrow]}}
  return s ? s[0] : 0;
}
static void push6(L *l, N *WEAVEC_OWNED n) {
  if (l->n == l->cap)
    abort();
  drop(l->at[l->n]);
  l->at[l->n++] = n;
}
int a8(L *l) {
  N *m = mk(1);
  setname(m, 65);
  char *s = m->name;
  if (!s) {
    drop(m);
    return 0;
  }
  push(l, m);
  int r = s[0];
  drop(pop(l));
// expected-error@+1 {{'s' was taken from 'l' before the call to 'pop', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return r + s[0];
}
int a9(L *l) {
  N *m = mk(1);
  setname(m, 65);
  const char *s = m->name;
  push(l, m);
  push(l, mk(2));
  return s ? s[0] : 0;
}
int b1(L *l, L *o) {
  N *m = mk(1);
  setname(m, 65);
  const char *s = m->name;
  push(l, m);
  clear(o);
  return s ? s[0] : 0;
}
static char *WEAVEC_OWNED WEAVEC_COUNTED_BY(4) gname;
static void pushg(L *l, N *WEAVEC_OWNED n) {
  free(gname);
  gname = n->name;
  n->name = NULL;
  if (l->n == l->cap)
    abort();
  l->at[l->n++] = n;
}
int c1(L *l) {
  N *m = mk(1);
  setname(m, 65);
  char *s = m->name;
  pushg(l, m);
  free(gname);
  gname = NULL;
// expected-error@+1 {{'s' points into what 'm' owned before it was moved to 'pushg' [weavec-safe:stale-borrow]}}
  return s ? s[0] : 0;
}
static char *WEAVEC_OWNED WEAVEC_COUNTED_BY(4) pushr(L *l, N *WEAVEC_OWNED n) {
  char *t = n->name;
  n->name = NULL;
  push(l, n);
  return t;
}
int c2(L *l) {
  N *m = mk(1);
  setname(m, 65);
  char *s = m->name;
  free(pushr(l, m));
// expected-error@+1 {{'s' points into what 'm' owned before it was moved to 'pushr' [weavec-safe:stale-borrow]}}
  return s ? s[0] : 0;
}
typedef struct K {
  N * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n;
  int cap;
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(4) spare;
} K;
static void pushk(K *l, N *WEAVEC_OWNED n) {
  char *t = l->spare;
  l->spare = n->name;
  n->name = t;
  if (l->n == l->cap)
    abort();
  l->at[l->n++] = n;
}
int c4(K *l) {
  N *m = mk(1);
  setname(m, 65);
  char *s = m->name;
  pushk(l, m);
  free(l->spare);
  l->spare = NULL;
// expected-error@+1 {{'s' points into what 'l->spare' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return s ? s[0] : 0;
}
int c5(K *l) {
  N *m = mk(1);
  setname(m, 65);
  char *s = m->name;
  pushk(l, m);
  return s ? s[0] : 0;
}
int c6(K *l) {
  N *m = mk(1);
  setname(m, 65);
  char *s = m->name;
  pushk(l, m);
  setname(m, 66);
// expected-error@+1 {{'s' may point into what 'm' owned before the call to 'setname', which may release or replace it [weavec-safe:stale-borrow]}}
  return s ? s[0] : 0;
}
static void pushh(L *l, N *WEAVEC_OWNED n) {
  if (gname)
    abort();
  gname = n->name;
  n->name = NULL;
  push(l, n);
}
int c7(L *l) {
  N *m = mk(1);
  setname(m, 65);
  char *s = m->name;
  pushh(l, m);
  free(gname);
  gname = NULL;
// expected-error@+1 {{'s' points into what 'm' owned before it was moved to 'pushh' [weavec-safe:stale-borrow]}}
  return s ? s[0] : 0;
}
typedef struct R {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(4) s;
  int ok;
} R;
static R pushs(L *l, N *WEAVEC_OWNED n) {
  R r = {n->name, 1};
  n->name = NULL;
  push(l, n);
  return r;
}
int c8(L *l) {
  N *m = mk(1);
  setname(m, 65);
  char *s = m->name;
  R r = pushs(l, m);
  free(r.s);
// expected-error@+1 {{'s' points into what 'm' owned before it was moved to 'pushs' [weavec-safe:stale-borrow]}}
  return s ? s[0] : 0;
}
static N *WEAVEC_OWNED pushn(L *l, N *WEAVEC_OWNED n) {
  N *x = mk(1);
  free(x->name);
  x->name = n->name;
  n->name = NULL;
  push(l, n);
  return x;
}
int c9(L *l) {
  N *m = mk(1);
  setname(m, 65);
  char *s = m->name;
  drop(pushn(l, m));
// expected-error@+1 {{'s' points into what 'm' owned before it was moved to 'pushn' [weavec-safe:stale-borrow]}}
  return s ? s[0] : 0;
}
