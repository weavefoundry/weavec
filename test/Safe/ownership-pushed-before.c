// RFC 0043 amendment 250: a pointer to a node of a list stays when a function
// that is given the address of the head puts another node there; and what a
// function stores through a pointer to an owner is no longer null.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct T {
  struct T *WEAVEC_OWNED next;
  int v;
} T;
typedef struct L {
  T *WEAVEC_OWNED head;
  int n;
} L;
T *WEAVEC_OWNED mk(int v);
void tdrop(T *WEAVEC_OWNED t);
static void push(T * WEAVEC_OWNED * h, T *WEAVEC_OWNED n) {
  n->next = *h;
  *h = n;
}
static void append(T * WEAVEC_OWNED * h, T *WEAVEC_OWNED n) {
  while (*h)
    h = &(*h)->next;
  *h = n;
}
static T *WEAVEC_OWNED pop(T * WEAVEC_OWNED * h) {
  T *n = *h;
  if (n) {
    *h = n->next;
    n->next = NULL;
  }
  return n;
}
static void rev(T * WEAVEC_OWNED * h) {
  T *r = NULL;
  T *n = *h;
  while (n) {
    T *x = n->next;
    n->next = r;
    r = n;
    n = x;
  }
  *h = r;
}
static void clear(T * WEAVEC_OWNED * h) {
  tdrop(*h);
  *h = NULL;
}
int s_a1(int c) {
  T *head = mk(1);
  T *j = head;
  push(&head, mk(c));
  int v = j->v;
  tdrop(head);
  return v;
}
int s_a2(int c) {
  T *head = mk(1);
  T *j = head;
  T *m = mk(c);
  push(&head, m);
  int v = j->v + m->v;
  tdrop(head);
  return v;
}
int s_a3(L *l, int c) {
  T *j = l->head;
  T *m = mk(c);
  push(&l->head, m);
  return j ? j->v + m->v : 0;
}
int s_a4(L *l, int c) {
  T *j = l->head;
  append(&l->head, mk(c));
  return j ? j->v : 0;
}
int s_a5(L *l, int c) {
  T *j = l->head;
  T *m = mk(c);
  append(&l->head, m);
  return j ? j->v + m->v : 0;
}
int s_a6(L *l) {
  T *j = l->head;
  rev(&l->head);
  return j ? j->v : 0;
}
int s_b1(L *l) {
  T *j = l->head;
  tdrop(pop(&l->head));
// expected-error@+1 {{'j' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int s_b2(L *l) {
  T *j = l->head;
  clear(&l->head);
// expected-error@+1 {{'j' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int s_b3(L *l, int c) {
  T *j = l->head;
  push(&l->head, mk(c));
  clear(&l->head);
// expected-error@+1 {{'j' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int s_b4(L *l, int c) {
  T *m = mk(c);
  push(&l->head, m);
  clear(&l->head);
// expected-error@+1 {{'m' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return m->v;
}
int s_b5(T * WEAVEC_OWNED * h, int c) {
  T *j = *h;
  push(h, mk(c));
  return j ? j->v : 0;
}
int s_b6(T * WEAVEC_OWNED * h, int c) {
  T *j = *h;
  push(h, mk(c));
  clear(h);
// expected-error@+1 {{'j' points into what '*h' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static T *WEAVEC_OWNED bin;
static void swapg(T * WEAVEC_OWNED * h) {
  T *t = *h;
  *h = bin;
  bin = t;
}
static void empty(void) {
  tdrop(bin);
  bin = NULL;
}
static void evict(T * WEAVEC_OWNED * h, T *WEAVEC_OWNED n) {
  if (*h && (*h)->v == n->v) {
    T *o = *h;
    *h = o->next;
    o->next = NULL;
    tdrop(o);
  }
  n->next = *h;
  *h = n;
}
static void two(T * WEAVEC_OWNED * h, T * WEAVEC_OWNED * g) {
  if (*h) {
    T *n = *h;
    *h = n->next;
    n->next = *g;
    *g = n;
  }
}
static int maybe(T * WEAVEC_OWNED * h, T *WEAVEC_OWNED n) {
  if (*h) {
    tdrop(n);
    return 0;
  }
  *h = n;
  return 1;
}
static void replace(T * WEAVEC_OWNED * h, T *WEAVEC_OWNED n) {
  tdrop(*h);
  *h = n;
}
void ext(T * WEAVEC_OWNED * h);
static void viaext(T * WEAVEC_OWNED * h) { ext(h); }
static void cut(T * WEAVEC_OWNED * h, int k) {
  while (*h && k-- > 0)
    h = &(*h)->next;
  tdrop(*h);
  *h = NULL;
}
static void addv(int *WEAVEC_OWNED WEAVEC_COUNTED_BY(*n) * at, int *n, int v) {
  int *p = realloc(*at, (size_t)(*n + 1) * sizeof *p);
  if (!p)
    abort();
  p[*n] = v;
  *at = p;
  *n += 1;
}
int t_a1(L *l) {
  T *j = l->head;
  swapg(&l->head);
  empty();
// expected-error@+1 {{'j' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int t_a2(L *l) {
  T *j = l->head;
  swapg(&l->head);
// expected-error@+1 {{'j' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int t_a3(L *l) {
  T *j = l->head;
  evict(&l->head, mk(3));
// expected-error@+1 {{'j' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int t_a4(L *l, L *o) {
  T *j = l->head;
  two(&l->head, &o->head);
  clear(&o->head);
// expected-error@+1 {{'j' points into what 'o->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int t_a5(L *l, L *o) {
  T *j = l->head;
  two(&l->head, &o->head);
  return j ? j->v : 0;
}
int t_a6(L *l, L *o) {
  T *j = l->head;
  two(&l->head, &o->head);
  clear(&l->head);
// expected-error@+1 {{'j' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int t_a7(L *l) {
  T *j = l->head;
  maybe(&l->head, mk(3));
  return j ? j->v : 0;
}
int t_a8(L *l) {
  T *j = l->head;
  T *m = mk(3);
  maybe(&l->head, m);
  return j ? j->v : 0;
}
int t_a9(L *l) {
  T *m = mk(3);
  maybe(&l->head, m);
// expected-error@+1 {{'m' is used after it was moved to 'maybe' [weavec-safe:owner-moved]}}
  return m->v;
}
int t_b1(L *l) {
  T *j = l->head;
  replace(&l->head, mk(3));
// expected-error@+1 {{'j' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int t_b2(L *l) {
  T *j = l->head;
  ext(&l->head);
// expected-error@+1 {{'j' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int t_b3(L *l) {
  T *j = l->head;
  viaext(&l->head);
// expected-error@+1 {{'j' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int t_b4(L *l) {
  T *j = l->head;
  cut(&l->head, 1);
// expected-error@+1 {{'j' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int t_b5(int c) {
  int *at = NULL;
  int n = 0;
  addv(&at, &n, c);
  int *p = &at[0];
  addv(&at, &n, c);
// expected-error@+1 {{'p' points into what 'at' owned before it was replaced [weavec-safe:stale-borrow]}}
  int v = *p;
  free(at);
  return v;
}
int t_b7(L *l) {
  T *WEAVEC_OWNED *s = &l->head;
  T *j = *s;
// expected-error@+1 {{the address of a pointer field cannot leave a safe function [weavec-safe:field-address]}}
  push(s, mk(4));
// expected-error@+1 {{the address of a pointer field cannot leave a safe function [weavec-safe:field-address]}}
  clear(s);
// expected-error@+1 {{'j' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int t_b8(L *l) {
  T *j = l->head;
  if (!j)
    return 0;
  T *k = j->next;
  push(&l->head, mk(4));
  return j->v + (k ? k->v : 0);
}
int t_b9(L *l) {
  T *j = l->head;
  if (!j)
    return 0;
  T *k = j->next;
  push(&l->head, mk(4));
  cut(&j->next, 0);
// expected-error@+1 {{'k' points into what 'j->next' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j->v + (k ? k->v : 0);
}
int t_c1(L *l) {
  T *j = l->head;
  if (!j)
    return 0;
  T *k = j->next;
  push(&l->head, mk(4));
  cut(&j->next, 0);
  return j->v;
}
int t_c3(int c) {
  T *head = mk(1);
  T *j = head;
  push(&head, mk(c));
  tdrop(head->next);
  head->next = NULL;
// expected-error@+1 {{'j' points into what 'head->next' owned before it was moved to 'tdrop' [weavec-safe:stale-borrow]}}
  int v = j->v;
  tdrop(head);
  return v;
}
typedef struct Q {
  T * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n;
  int cap;
} Q;
static void p1(L *h, T *WEAVEC_OWNED n) {
  tdrop(bin);
  bin = h->head;
  h->head = n;
  tdrop(bin);
  bin = NULL;
}
int u_a1(L *l) {
  T *j = l->head;
  p1(l, mk(3));
// expected-error@+1 {{'j' was taken from 'l' before the call to 'p1', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void p2(L *h, T *WEAVEC_OWNED n) {
  T *o = h->head;
  h->head = n;
  tdrop(o);
}
int u_a2(L *l) {
  T *j = l->head;
  p2(l, mk(3));
// expected-error@+1 {{'j' was taken from 'l' before the call to 'p2', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void p3(L *h, T *WEAVEC_OWNED n) {
  T *o = n;
  tdrop(o->next);
  o->next = h->head;
  h->head = NULL;
  tdrop(n);
}
int u_a3(L *l) {
  T *j = l->head;
  p3(l, mk(3));
// expected-error@+1 {{'j' was taken from 'l' before the call to 'p3', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void p4(L *h, T *WEAVEC_OWNED n) {
  T **p = &n->next;
  while (*p)
    p = &(*p)->next;
  *p = h->head;
  h->head = NULL;
  tdrop(n);
}
int u_a4(L *l) {
  T *j = l->head;
  p4(l, mk(3));
// expected-error@+1 {{'j' was taken from 'l' before the call to 'p4', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int u_a5(L *l) {
  T *m = mk(3);
  T *j = l->head;
  p4(l, m);
// expected-error@+1 {{'j' was taken from 'l' before the call to 'p4', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void p6(L *h, T *WEAVEC_OWNED n) {
  append(&n->next, h->head);
  h->head = NULL;
  tdrop(n);
}
int u_a6(L *l) {
  T *j = l->head;
  p6(l, mk(3));
// expected-error@+1 {{'j' was taken from 'l' before the call to 'p6', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void p7(L *h, T *WEAVEC_OWNED n) {
  push(&n, h->head);
  h->head = NULL;
  tdrop(n);
}
int u_a7(L *l) {
  T *j = l->head;
  p7(l, mk(3));
// expected-error@+1 {{'j' was taken from 'l' before the call to 'p7', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void p8(L *h, T *WEAVEC_OWNED n) {
  T *x = h->head;
  if (x) {
    h->head = NULL;
    append(&x, n);
    n = x;
  }
  tdrop(n);
}
int u_a8(L *l) {
  T *j = l->head;
  p8(l, mk(3));
// expected-error@+1 {{'j' was taken from 'l' before the call to 'p8', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void p9(L *h, T *WEAVEC_OWNED n) {
  T *t = h->head;
  h->head = n;
  n = t;
  tdrop(n);
}
int u_a9(L *l) {
  T *j = l->head;
  p9(l, mk(3));
// expected-error@+1 {{'j' was taken from 'l' before the call to 'p9', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void q2(L *h, L o) {
  tdrop(h->head);
  h->head = o.head;
}
int u_b2(L *l) {
  T *j = l->head;
  L m = {mk(3)};
  q2(l, m);
// expected-error@+1 {{'j' was taken from 'l' before the call to 'q2', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void q3(Q *q, T *WEAVEC_OWNED n) {
  for (int i = 0; i < q->n; i++)
    if (q->at[i] && q->at[i]->v == n->v) {
      T *o = q->at[i];
      q->at[i] = n;
      tdrop(o);
      return;
    }
  tdrop(n);
}
int u_b3(Q *l) {
  T *j = l->at[0];
  q3(l, mk(3));
// expected-error@+1 {{'j' was taken from 'l' before the call to 'q3', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void q4(Q *q, T *WEAVEC_OWNED n) {
  if (q->n < q->cap)
    q->at[q->n++] = n;
  else
    tdrop(n);
}
int u_b4(Q *l) {
  T *j = l->at[0];
  q4(l, mk(3));
  return j ? j->v : 0;
}
static void q5(Q *q, T *WEAVEC_OWNED n, int w) {
  while (q->n > w)
    tdrop(q->at[--q->n]);
  tdrop(n);
}
int u_b5(Q *l) {
  T *j = l->at[0];
  q5(l, mk(3), 0);
// expected-error@+1 {{'j' was taken from 'l' before the call to 'q5', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int u_b6(Q *l) {
  T *m = mk(3);
  T *j = m;
  q4(l, m);
// expected-error@+1 {{'j' points into what 'm' owned before it was moved to 'q4' [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int u_b7(Q *l) {
  T *m = mk(3);
  T *j = l->at[0];
  if (l->n & 1)
    j = m;
  q4(l, m);
// expected-error@+1 {{'j' was taken from 'l' before the call to 'q4', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int u_b8(Q *l) {
  T *m = mk(3);
  T *j = m->next;
  q4(l, m);
// expected-error@+1 {{'j' points into what 'm' owned before it was moved to 'q4' [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int u_b9(Q *l) {
  T *m = l->at[l->n - 1];
  T *j = m;
  l->at[--l->n] = NULL;
  q4(l, m);
// expected-error@+1 {{'j' points into what 'm' owned before it was moved to 'q4' [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int u_c1(Q *l) {
  T *j = l->at[l->n - 1];
  T *m = l->at[--l->n];
  l->at[l->n] = NULL;
  q4(l, m);
// expected-error@+1 {{'j' points into what 'l->at[...]' owned before it was replaced [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int u_c2(Q *l) {
  T *j = l->at[0];
// expected-error@+1 {{'l->at[--l->n]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  q4(l, l->at[--l->n]);
// expected-error@+1 {{'j' was taken from 'l' before the call to 'q4', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void r2(L *h, T *WEAVEC_OWNED n) {
  T *t = h->head;
  h->head = n->next;
  n->next = t;
  tdrop(n);
}
int u_d2(L *l) {
  T *j = l->head;
  r2(l, mk(3));
// expected-error@+1 {{'j' was taken from 'l' before the call to 'r2', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void r3(L *h, T *WEAVEC_OWNED n) {
  for (T *e = n; e; e = e->next)
    if (!e->next) {
      e->next = h->head;
      h->head = NULL;
      break;
    }
  tdrop(n);
}
int u_d3(L *l) {
  T *j = l->head;
  r3(l, mk(3));
// expected-error@+1 {{'j' was taken from 'l' before the call to 'r3', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
typedef struct W {
  T *WEAVEC_OWNED t;
  struct W *WEAVEC_OWNED more;
} W;
void wdrop(W *WEAVEC_OWNED w);
W *WEAVEC_OWNED mkw(void);
static T * WEAVEC_OWNED * slot(W *w) { return &w->t; }
static void r4(L *h, W *WEAVEC_OWNED w) {
  tdrop(w->t);
  w->t = h->head;
  h->head = NULL;
  wdrop(w);
}
int u_d4(L *l) {
  T *j = l->head;
  r4(l, mkw());
// expected-error@+1 {{'j' was taken from 'l' before the call to 'r4', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void r5(L *h, W *WEAVEC_OWNED w) {
  T *WEAVEC_OWNED *s = slot(w);
  tdrop(*s);
  *s = h->head;
  h->head = NULL;
  wdrop(w);
}
int u_d5(L *l) {
  T *j = l->head;
  r5(l, mkw());
// expected-error@+1 {{'j' was taken from 'l' before the call to 'r5', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
static void v_add2(L *l, int v) {
  T **p = &l->head;
  while (*p)
    p = &(*p)->next;
  *p = mk(v);
}
void v_a1(L *l) {
  tdrop(l->head);
  l->head = NULL;
  v_add2(l, 1);
// expected-error@+1 {{'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  l->head = mk(2);
}
void v_a2(L *l) {
  tdrop(l->head);
  l->head = NULL;
  v_add2(l, 1);
  tdrop(l->head);
  l->head = mk(2);
}
void v_a3(void) {
  L l = {NULL};
  v_add2(&l, 3);
// expected-error@+1 {{'l.head' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
void v_a4(void) {
  L l = {NULL};
  v_add2(&l, 3);
  tdrop(l.head);
}
static void v_cut2(L *l) {
  T **p = &l->head;
  if (*p) {
    T *x = *p;
    *p = x->next;
    x->next = NULL;
    tdrop(x);
  }
}
int v_a5(L *l) {
  T *j = l->head;
  v_cut2(l);
// expected-error@+1 {{'j' was taken from 'l' before the call to 'v_cut2', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
void v_a6(T *WEAVEC_OWNED n) {
  tdrop(n->next);
  n->next = NULL;
  L l = {n};
  v_add2(&l, 4);
// expected-error@+1 {{'l.head->next' may still own its block when 'l.head' is released [weavec-safe:owner-leak]}}
  free(l.head);
}
static void v_add3(L *l, int v) {
  tdrop(l->head);
  l->head = mk(v);
}
void v_b1(L *l) {
  tdrop(l->head);
  l->head = NULL;
  v_add3(l, 1);
// expected-error@+1 {{'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  l->head = mk(2);
}
void v_b2(void) {
  L l = {NULL};
  v_add3(&l, 3);
// expected-error@+1 {{'l.head' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
static void v_add4(L *l, int v) {
  T *WEAVEC_OWNED *p = &l->head;
  while (*p)
    p = &(*p)->next;
  *p = mk(v);
}
void v_b3(L *l) {
  tdrop(l->head);
  l->head = NULL;
  v_add4(l, 1);
// expected-error@+1 {{'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  l->head = mk(2);
}
void v_b4(void) {
  L l = {NULL};
  v_add4(&l, 3);
// expected-error@+1 {{'l.head' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
static void v_add5(L *l, int v) {
  T *p = l->head;
  while (p && p->next)
    p = p->next;
  if (p)
    p->next = mk(v);
  else
    l->head = mk(v);
}
void v_b5(L *l) {
  tdrop(l->head);
  l->head = NULL;
  v_add5(l, 1);
// expected-error@+1 {{'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  l->head = mk(2);
}
void v_b6(void) {
  L l = {NULL};
  v_add5(&l, 3);
// expected-error@+1 {{'l.head' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
