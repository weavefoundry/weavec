// RFC 0043 amendment 242: where in the block that a function returns each of
// its arguments is.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct N {
  struct N *WEAVEC_OWNED next;
  struct N *WEAVEC_OWNED kids;
  int v;
} N;
typedef struct L {
  N *WEAVEC_OWNED head;
  int n;
} L;
static void drop(N *WEAVEC_OWNED n) {
  while (n) {
    N *x = n->next;
    drop(n->kids);
    free(n);
    n = x;
  }
}
static N *WEAVEC_OWNED wrap(N *WEAVEC_OWNED n) {
  N *p = calloc(1, sizeof *p);
  if (!p)
    abort();
  p->kids = n;
  return p;
}
static N *WEAVEC_OWNED two(N *WEAVEC_OWNED n) { return wrap(wrap(n)); }
static void cut(N *n) {
  drop(n->kids);
  n->kids = NULL;
}
int a1(N *WEAVEC_OWNED m) {
  N *w = two(m);
  cut(m);
  int r = m->v;
  drop(w);
  return r;
}
int a2(N *WEAVEC_OWNED m) {
  N *w = wrap(m);
  cut(m);
  int r = m->v;
  drop(w);
  return r;
}
int a3(L *a, N *WEAVEC_OWNED m) {
  N *w = wrap(m);
  cut(m);
  w->next = a->head;
  a->head = w;
  return m->v;
}
int a4(N *WEAVEC_OWNED m) {
  N *w = two(m);
  cut(w->kids);
// expected-error@+1 {{'m' was taken from 'w->kids' before the call to 'cut', which may release or replace what 'w->kids' owns [weavec-safe:stale-borrow]}}
  int r = m->v;
  drop(w);
  return r;
}
int a5(N *WEAVEC_OWNED m) {
  N *w = two(m);
  cut(w);
// expected-error@+1 {{'m' was taken from 'w' before the call to 'cut', which may release or replace what 'w' owns [weavec-safe:stale-borrow]}}
  int r = m->v;
  drop(w);
  return r;
}
static void push(L *a, N *WEAVEC_OWNED n) {
  n->next = a->head;
  a->head = n;
}
int b1(L *a, N *WEAVEC_OWNED m) {
  push(a, m);
  cut(m);
  return m->v;
}
int b2(L *a, N *WEAVEC_OWNED m) {
  m->next = a->head;
  a->head = m;
  cut(m);
  return m->v;
}
int b4(L *a, N *WEAVEC_OWNED m) {
  N *k = m->kids;
  push(a, m);
  cut(m);
// expected-error@+1 {{'k' may point into what 'm' owned before the call to 'cut', which may release or replace it [weavec-safe:stale-borrow]}}
  return k ? k->v : 0;
}
N *find(L *a WEAVEC_LIFETIMEBOUND, int v);
int b5(L *a) {
  N *k = find(a, 3);
  if (!k)
    return 0;
  cut(k);
  return k->v;
}
int b6(L *a) {
  N *k = find(a, 3);
  N *j = find(a, 4);
  if (!k || !j)
    return 0;
// expected-error@+1 {{'k' was taken from 'a' before the call to 'find', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
  cut(k);
// expected-error@+1 {{'j' may point into what 'k' owned before the call to 'cut', which may release or replace it [weavec-safe:stale-borrow]}}
  return j->v;
}
static N *WEAVEC_OWNED same(N *WEAVEC_OWNED n) { return n; }
int c1(N *WEAVEC_OWNED m) {
  N *w = same(m);
  cut(m);
  int r = w->v;
  drop(w);
  return r;
}
int c2(N *WEAVEC_OWNED m) {
  N *w = same(m);
  cut(w);
  int r = m->v;
  drop(w);
  return r;
}
int c3(N *WEAVEC_OWNED m) {
  N *w = wrap(m);
  N *k = w->kids;
  w->kids = NULL;
  drop(k);
// expected-error@+1 {{'m' points into what 'k' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  int r = m->v;
  drop(w);
  return r;
}
int c4(N *WEAVEC_OWNED m) {
  N *w = wrap(m);
  N *k = m->kids;
  m->kids = NULL;
  drop(k);
  int r = m->v;
  drop(w);
  return r;
}
int c5(N *WEAVEC_OWNED m) {
  N *w = wrap(m);
  drop(w->kids);
  w->kids = NULL;
// expected-error@+1 {{'m' points into what 'w->kids' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  int r = m->v;
  drop(w);
  return r;
}
int c6(N *WEAVEC_OWNED m) {
  N *w = wrap(m);
  N *j = w->kids;
  drop(m->kids);
  m->kids = NULL;
  int r = j->v;
  drop(w);
  return r;
}
int c7(N *WEAVEC_OWNED m) {
  N *w = wrap(m);
  N *j = w->kids->kids;
  drop(m->kids);
  m->kids = NULL;
// expected-error@+1 {{'j' points into what 'w->kids->kids' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  int r = j ? j->v : 0;
  drop(w);
  return r;
}
int c8(N *WEAVEC_OWNED m) {
  N *w = wrap(m);
  N *j = m->kids;
  drop(w->kids->kids);
  w->kids->kids = NULL;
// expected-error@+1 {{'j' points into what 'w->kids->kids' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  int r = j ? j->v : 0;
  drop(w);
  return r;
}
int c9(N *WEAVEC_OWNED m) {
  N *w = wrap(m);
// expected-error@+1 {{'m' is given up again after it was moved to 'wrap' [weavec-safe:owner-moved]}}
  free(m);
  int r = w->v;
  drop(w);
  return r;
}
int d1(N *WEAVEC_OWNED m) {
  N *k = m->kids;
  N *w = wrap(m);
  drop(m->kids);
  m->kids = NULL;
// expected-error@+1 {{'k' points into what 'w->kids->kids' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  int r = k ? k->v : 0;
  drop(w);
  return r;
}
int d2(N *WEAVEC_OWNED m) {
  N *k = m->kids;
  N *w = wrap(m);
  int r = k ? k->v : 0;
  drop(w);
  return r;
}
static N *WEAVEC_OWNED both(N *WEAVEC_OWNED l, N *WEAVEC_OWNED r) {
  N *p = calloc(1, sizeof *p);
  if (!p)
    abort();
  p->kids = l;
  p->next = r;
  return p;
}
int e1(N *WEAVEC_OWNED m, N *WEAVEC_OWNED k) {
  N *w = both(m, k);
  drop(w->next);
  w->next = NULL;
  int r = m->v;
  drop(w);
  return r;
}
int e2(N *WEAVEC_OWNED m, N *WEAVEC_OWNED k) {
  N *w = both(m, k);
  drop(w->next);
  w->next = NULL;
// expected-error@+1 {{'k' points into what 'w->next' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  int r = k->v;
  drop(w);
  return r;
}
int e3(N *WEAVEC_OWNED m, N *WEAVEC_OWNED k) {
  N *w = both(wrap(m), k);
  drop(w->next);
  w->next = NULL;
  int r = m->v;
  drop(w);
  return r;
}
int e4(N *WEAVEC_OWNED m, N *WEAVEC_OWNED k) {
  N *w = both(wrap(m), k);
  cut(w->kids);
// expected-error@+1 {{'m' was taken from 'w->kids' before the call to 'cut', which may release or replace what 'w->kids' owns [weavec-safe:stale-borrow]}}
  int r = m->v;
  drop(w);
  return r;
}
int e5(N *WEAVEC_OWNED m) {
  N *w = two(m);
  cut(w->kids->kids);
  int r = m->v;
  drop(w);
  return r;
}
int e6(N *WEAVEC_OWNED m) {
  N *w = two(m);
  cut(w->kids);
// expected-error@+1 {{'m' was taken from 'w->kids' before the call to 'cut', which may release or replace what 'w->kids' owns [weavec-safe:stale-borrow]}}
  int r = m->v;
  drop(w);
  return r;
}
static N *WEAVEC_OWNED which(N *WEAVEC_OWNED l, int c) {
  N *p = calloc(1, sizeof *p);
  if (!p)
    abort();
  if (c)
    p->kids = l;
  else
    p->next = l;
  return p;
}
int e7(N *WEAVEC_OWNED m) {
// expected-error@+1 {{'m' is moved to 'which' (argument 1) and passed to it again (argument 2) [weavec-safe:owner-moved]}}
  N *w = which(m, m->v);
  drop(w->next);
  w->next = NULL;
// expected-error@+1 {{'m' points into what 'w->next' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  int r = m->v;
  drop(w);
  return r;
}
