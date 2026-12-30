// RFC 0043 amendment 249: a call that takes a block over stores it below what
// it is given, or releases it: what points to the elements that were there
// stays.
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
int a1(L *b, int c) {
  N *j = get(b, c - 1);
  N *m = mk(c);
  push(b, m);
  return j ? j->v : 0;
}
int a2(L *b, int c) {
  N *j = b->at[0];
  N *m = mk(c);
  push(b, m);
  return j ? j->v : 0;
}
int a3(L *b, int c) {
  N *j = get(b, c - 1);
  push(b, mk(c));
  return j ? j->v : 0;
}
static void push2(L *l, N *WEAVEC_OWNED n) {
  if (l->n < l->cap)
    l->at[l->n++] = n;
  else
    drop(n);
}
int a4(L *b, int c) {
  N *j = get(b, c - 1);
  N *m = mk(c);
  push2(b, m);
  return j ? j->v : 0;
}
static void push3(L *l, N *WEAVEC_OWNED n) {
  if (l->n == l->cap)
    abort();
  l->at[l->n++] = n;
}
int a5(L *b, int c) {
  N *j = get(b, c - 1);
  N *m = mk(c);
  push3(b, m);
  return j ? j->v : 0;
}
static void grow(L *l) {
  int c = l->cap ? l->cap * 2 : 2;
  N *WEAVEC_OWNED *p = realloc(l->at, (size_t)c * sizeof *p);
  if (!p)
    abort();
  for (int i = l->n; i < c; i++)
    p[i] = NULL;
  l->at = p;
  l->cap = c;
}
int a6(L *b, int c) {
  N *j = get(b, c - 1);
  grow(b);
  return j ? j->v : 0;
}
static void push4(L *l, N *WEAVEC_OWNED n) {
  if (l->n == l->cap)
    grow(l);
  l->at[l->n++] = n;
}
int a7(L *b, int c) {
  N *j = get(b, c - 1);
  N *m = mk(c);
  push4(b, m);
  return j ? j->v : 0;
}
int a8(L *b, int c) {
  N *m = mk(c);
  push4(b, m);
  return m->v;
}
int a9(L *b, int c) {
  N *m = mk(c);
  push(b, m);
  return m->v;
}
int b1(L *b, int c) {
  N *j = b->at[0];
  N *m = mk(c);
  push(b, m);
  drop(pop(b));
// expected-error@+1 {{'j' was taken from 'b' before the call to 'pop', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int b2(L *b, int c) {
  N *j = b->at[0];
  N *m = mk(c);
  push(b, m);
  clear(b);
// expected-error@+1 {{'j' was taken from 'b' before the call to 'clear', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void swapin(L *l, N *WEAVEC_OWNED n) {
  drop(l->at[0]);
  l->at[0] = n;
}
int b3(L *b, int c) {
  N *j = b->at[0];
  N *m = mk(c);
  swapin(b, m);
// expected-error@+1 {{'j' was taken from 'b' before the call to 'swapin', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
typedef struct P {
  N * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(2) kids;
  struct P *WEAVEC_OWNED up;
} P;
static void under(P * WEAVEC_OWNED * at, P *WEAVEC_OWNED n) {
  n->up = *at;
  *at = n;
}
void pdrop(P *WEAVEC_OWNED p);
int b4(P * WEAVEC_OWNED * at, P *WEAVEC_OWNED n) {
  if (!*at) {
    pdrop(n);
    return 0;
  }
  P *j = *at;
  under(at, n);
  int v = j->up ? 1 : 0;
  return v;
}
int b5(P * WEAVEC_OWNED * at, P *WEAVEC_OWNED n) {
  if (!*at) {
    pdrop(n);
    return 0;
  }
  P *j = *at;
  under(at, n);
  pdrop(*at);
  *at = NULL;
// expected-error@+1 {{'j' points into what '*at' owned before it was moved to 'pdrop' [weavec-safe:stale-borrow]}}
  return j->up ? 1 : 0;
}
int b6(P * WEAVEC_OWNED * at, P *WEAVEC_OWNED n) {
  if (!*at) {
    pdrop(n);
    return 0;
  }
  P *j = *at;
  P *k = n;
  under(at, n);
  pdrop(k->up);
  k->up = NULL;
// expected-error@+1 {{'j' points into what 'k->up' owned before it was moved to 'pdrop' [weavec-safe:stale-borrow]}}
  return j->up ? 1 : 0;
}
static int full(L *l, N *WEAVEC_OWNED n) {
  if (l->n == l->cap) {
    drop(n);
    return -1;
  }
  l->at[l->n++] = n;
  return 0;
}
int c1(L *b, int c) {
  N *j = b->at[0];
  N *m = mk(c);
  if (full(b, m) < 0)
    return 0;
  return j ? j->v : 0;
}
int c2(L *b, int c) {
  N *j = b->at[0];
  N *m = mk(c);
  if (full(b, m) < 0)
    c = 1;
  return j ? j->v + c : 0;
}
int c3(L *b, int c) {
  N *j = b->at[0];
  N *m = mk(c);
  int r = full(b, m);
// expected-error@+1 {{'m' is used after it was moved to 'full' [weavec-safe:owner-moved]}}
  return r + m->v;
}
static int evict(L *l, N *WEAVEC_OWNED n) {
  if (l->n == l->cap) {
    drop(l->at[0]);
    l->at[0] = n;
    return -1;
  }
  l->at[l->n++] = n;
  return 0;
}
int c4(L *b, int c) {
  N *j = b->at[0];
  N *m = mk(c);
  if (evict(b, m) < 0)
    c = 1;
// expected-error@+1 {{'j' was taken from 'b' before the call to 'evict', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  return j ? j->v + c : 0;
}
static void trade(L *l, N *WEAVEC_OWNED n) {
  N *x = l->at[0];
  l->at[0] = n;
  drop(x);
}
int c5(L *b, int c) {
  N *j = b->at[0];
  N *m = mk(c);
  trade(b, m);
// expected-error@+1 {{'j' was taken from 'b' before the call to 'trade', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  return j ? j->v + c : 0;
}
typedef struct T {
  struct T *WEAVEC_OWNED next;
  int v;
} T;
void tdrop(T *WEAVEC_OWNED t) {
  while (t) {
    T *x = t->next;
    free(t);
    t = x;
  }
}
static void odd(T * WEAVEC_OWNED * h, T *WEAVEC_OWNED n) {
  n->next = *h;
  *h = NULL;
  tdrop(n);
}
int d1(T * WEAVEC_OWNED * h, T *WEAVEC_OWNED n) {
  T *j = *h;
  odd(h, n);
// expected-error@+1 {{'j' points into what '*h' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
typedef struct H {
  T *WEAVEC_OWNED head;
} H;
static void odd2(H *h, T *WEAVEC_OWNED n) {
  n->next = h->head;
  h->head = NULL;
  tdrop(n);
}
int d2(H *h, T *WEAVEC_OWNED n) {
  T *j = h->head;
  odd2(h, n);
// expected-error@+1 {{'j' was taken from 'h' before the call to 'odd2', which may release or replace what 'h' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void link_(T *n, T *WEAVEC_OWNED m) { n->next = m; }
static void odd3(H *h, T *WEAVEC_OWNED n) {
  T *m = h->head;
  h->head = NULL;
  link_(n, m);
  tdrop(n);
}
int d3(H *h, T *WEAVEC_OWNED n) {
  T *j = h->head;
  odd3(h, n);
// expected-error@+1 {{'j' was taken from 'h' before the call to 'odd3', which may release or replace what 'h' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
