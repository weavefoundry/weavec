// RFC 0043 amendments 246 and 247: a node that a local found earlier and that
// is then taken out of its list through a pointer to a link, by the function
// itself or by one that returns it. What was saved of its link is where the
// node was; what pointed to the node points to what was returned.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct T {
  struct T *WEAVEC_OWNED next;
  struct T *WEAVEC_OWNED kids;
  int v;
} T;
typedef struct R {
  T *WEAVEC_OWNED head;
  int n;
} R;
typedef struct S {
  struct S *WEAVEC_OWNED next;
  int v;
} S;
static void tdrop(T *WEAVEC_OWNED n) {
  while (n) {
    T *x = n->next;
    tdrop(n->kids);
    free(n);
    n = x;
  }
}
static T *find(const R *r, int v) {
  for (T *n = r->head; n; n = n->next)
    if (n->v == v)
      return n;
  return NULL;
}
void a1(R *r, int v) {
  T *n = find(r, v);
  if (!n)
    return;
  T **p = &r->head;
  while (*p != n)
    p = &(*p)->next;
  *p = n->next;
  n->next = NULL;
  tdrop(n);
}
void a2(R *r, int v) {
  T *n = find(r, v);
  if (!n)
    return;
  T **p = &r->head;
  while (*p && *p != n)
    p = &(*p)->next;
  if (*p) {
    *p = n->next;
    n->next = NULL;
    tdrop(n);
  }
}
void a3(R *r, int v) {
  T *n = r->head;
  while (n && n->v != v)
    n = n->next;
  if (!n)
    return;
  T **p = &r->head;
  while (*p != n)
    p = &(*p)->next;
  *p = n->next;
  n->next = NULL;
  tdrop(n);
}
void a4(R *r, int v) {
  T *n = r->head;
  T *prev = NULL;
  while (n && n->v != v) {
    prev = n;
    n = n->next;
  }
  if (!n)
    return;
  if (prev)
    prev->next = n->next;
  else
    r->head = n->next;
  n->next = NULL;
  tdrop(n);
}
void a5(R *r) {
  T *best = r->head;
  if (!best)
    return;
  for (T *n = best->next; n; n = n->next)
    if (n->v > best->v)
      best = n;
  T **p = &r->head;
  while (*p != best)
    p = &(*p)->next;
  *p = best->next;
  best->next = NULL;
  tdrop(best);
}
void a6(R *r) {
  T **best = &r->head;
  if (!*best)
    return;
  for (T **p = &(*best)->next; *p; p = &(*p)->next)
    if ((*p)->v > (*best)->v)
      best = p;
  T *n = *best;
  *best = n->next;
  n->next = NULL;
  tdrop(n);
}
void a7(R *r) {
  T *best = r->head;
  if (!best)
    return;
  T *prev = NULL;
  T *bp = NULL;
  for (T *n = best; n; n = n->next) {
    if (n->v > best->v) {
      best = n;
      bp = prev;
    }
    prev = n;
  }
  if (bp)
    bp->next = best->next;
  else
    r->head = best->next;
  best->next = NULL;
  tdrop(best);
}
void a8(R *r) {
  T *best = r->head;
  if (!best)
    return;
  for (T *n = best->next; n; n = n->next)
    if (n->v > best->v)
      best = n;
  if (r->head == best)
    r->head = best->next;
  else {
    T *p = r->head;
    while (p->next != best)
      p = p->next;
    p->next = best->next;
  }
  best->next = NULL;
  tdrop(best);
}
T *WEAVEC_OWNED a9(R *r) {
  T *best = r->head;
  if (!best)
    return NULL;
  for (T *n = best->next; n; n = n->next)
    if (n->v > best->v)
      best = n;
  T **p = &r->head;
  while (*p != best)
    p = &(*p)->next;
  *p = best->next;
  best->next = NULL;
  return best;
}
void pa1(R *r, T *b) {
  T **p = &r->head;
  T *best = r->head;
  if (r->n)
    best = b;
  while (*p != best)
    p = &(*p)->next;
  *p = best->next;
  best->next = NULL;
  tdrop(best);
}
void pa2(R *r) {
  T *n = r->head;
  T *best = NULL;
  while (n) {
    best = n;
    n = n->next;
  }
  if (!best)
    return;
  T **p = &r->head;
  while (*p != best)
    p = &(*p)->next;
  *p = best->next;
  best->next = NULL;
  tdrop(best);
}
void pa3(R *r) {
  T *n = r->head;
  T *best = n;
  if (!n)
    return;
  n = n->next;
  if (n)
    best = n;
  T **p = &r->head;
  while (*p != best)
    p = &(*p)->next;
  *p = best->next;
  best->next = NULL;
  tdrop(best);
}
void pa4(R *r) {
  T *n = r->head;
  if (!n)
    return;
  n = n->next;
  if (!n)
    return;
  T *best = n;
  T **p = &r->head;
  while (*p != best)
    p = &(*p)->next;
  *p = best->next;
  best->next = NULL;
  tdrop(best);
}
void pa5(R *r) {
  T *n = r->head;
  if (!n)
    return;
  T *best = n->next;
  if (!best)
    return;
  T **p = &r->head;
  while (*p != best)
    p = &(*p)->next;
  *p = best->next;
  best->next = NULL;
  tdrop(best);
}
void pa6(R *r) {
  T *best = r->head;
  if (!best)
    return;
  T **p = &r->head;
  while (*p != best)
    p = &(*p)->next;
  *p = best->next;
  best->next = NULL;
  tdrop(best);
}
int qa1(S * WEAVEC_OWNED * r, S *n) {
  S *x = n->next;
  S **p = r;
  while (*p != n)
    p = &(*p)->next;
  *p = n->next;
  free(n);
  return x ? x->v : 0;
}
int qa2(S * WEAVEC_OWNED * r, S *n) {
  S *x = n->next;
  S **p = r;
  while (*p != n)
    p = &(*p)->next;
  *p = x;
  free(n);
  return x ? x->v : 0;
}
int qa3(S * WEAVEC_OWNED * r) {
  S *n = *r;
  while (n && n->v)
    n = n->next;
  if (!n)
    return 0;
  S *x = n->next;
  S **p = r;
  while (*p != n)
    p = &(*p)->next;
  *p = n->next;
  free(n);
  return x ? x->v : 0;
}
int qa4(S * WEAVEC_OWNED * r) {
  S *n = *r;
  if (!n)
    return 0;
  S *x = n->next;
  S **p = r;
  while (*p != n)
    p = &(*p)->next;
  *p = n->next;
  free(n);
  return x ? x->v : 0;
}
int qa5(S * WEAVEC_OWNED * r) {
  S **p = r;
  if (!*p)
    return 0;
  S *n = *p;
  S *x = n->next;
  *p = n->next;
  free(n);
  return x ? x->v : 0;
}
int qb1(S * WEAVEC_OWNED * r) {
  S *n = *r;
  while (n && n->v)
    n = n->next;
  if (!n)
    return 0;
  S *x = n->next;
  S **p = r;
  while (*p != n)
    p = &(*p)->next;
  *p = n->next;
  free(n);
  S *y = *r;
  if (y) {
    *r = y->next;
    free(y);
  }
// expected-error@+1 {{'x' points into what 'y' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return x ? x->v : 0;
}
int qb2(S * WEAVEC_OWNED * r) {
  S *n = *r;
  while (n && n->v)
    n = n->next;
  if (!n)
    return 0;
  S *x = n;
  S **p = r;
  while (*p != n)
    p = &(*p)->next;
  *p = n->next;
// expected-error@+1 {{'n' is given up while '*r' still owns its block [weavec-safe:owner-moved]}}
  free(n);
  return x ? x->v : 0;
}
int qb3(S * WEAVEC_OWNED * r) {
  S *n = *r;
  while (n && n->v)
    n = n->next;
  if (!n)
    return 0;
  S *x = n->next;
  S **p = r;
  while (*p != n)
    p = &(*p)->next;
  *p = NULL;
// expected-error@+1 {{'n' is given up while '*r' still owns its block [weavec-safe:owner-moved]}}
  free(n);
  return x ? x->v : 0;
}
int qb4(R *r) {
  T *n = r->head;
  while (n && n->v)
    n = n->next;
  if (!n)
    return 0;
  T *x = n->kids;
  T **p = &r->head;
  while (*p != n)
    p = &(*p)->next;
  *p = n->next;
  n->next = NULL;
  tdrop(n);
// expected-error@+1 {{'x' points into what 'r->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return x ? x->v : 0;
}
int qb5(R *r) {
  T *n = r->head;
  while (n && n->v)
    n = n->next;
  if (!n)
    return 0;
  T *x = n->next;
  T **p = &r->head;
  while (*p != n)
    p = &(*p)->next;
  *p = n->next;
// expected-error@+1 {{'n' is moved to 'tdrop' while 'n->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  tdrop(n);
  return x ? x->v : 0;
}
int qb6(R *r, T *o) {
  T *n = r->head;
  while (n && n->v)
    n = n->next;
  if (!n)
    return 0;
  T *x = n->next;
  T **p = &r->head;
  while (*p != n)
    p = &(*p)->next;
  n->next = o->kids;
  o->kids = NULL;
  *p = n->next;
  n->next = NULL;
  tdrop(n);
// expected-error@+1 {{'x' points into what 'r->head->next' owned before it was replaced [weavec-safe:stale-borrow]}}
  return x ? x->v : 0;
}
int qb7(S * WEAVEC_OWNED * r) {
  S *n = *r;
  while (n && n->v)
    n = n->next;
  if (!n)
    return 0;
  S *x = n->next;
  S **p = r;
  while (*p != n)
    p = &(*p)->next;
  *p = n->next;
  free(n);
  while (*r) {
    S *y = *r;
    *r = y->next;
    free(y);
  }
// expected-error@+1 {{'x' points into what 'y' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return x ? x->v : 0;
}
int qb8(R *r) {
  T *best = r->head;
  if (!best)
    return 0;
  for (T *n = best->next; n; n = n->next)
    if (n->v > best->v)
      best = n;
  T **p = &r->head;
  while (*p != best)
    p = &(*p)->next;
  *p = best->next;
  best->next = NULL;
  tdrop(best);
// expected-error@+1 {{'best' is used after it was moved to 'tdrop' [weavec-safe:owner-moved]}}
  return best->v;
}
int qb9(R *r) {
  T *best = r->head;
  if (!best)
    return 0;
  for (T *n = best->next; n; n = n->next)
    if (n->v > best->v)
      best = n;
  T **p = &r->head;
  while (*p != best)
    p = &(*p)->next;
  *p = best->next;
  best->next = NULL;
  tdrop(best);
  return r->head ? r->head->v : 0;
}
int qc1(R *r) {
  T *best = r->head;
  if (!best)
    return 0;
  T *f = best;
  for (T *n = best->next; n; n = n->next)
    if (n->v > best->v)
      best = n;
  T **p = &r->head;
  while (*p != best)
    p = &(*p)->next;
  *p = best->next;
  best->next = NULL;
  tdrop(best);
// expected-error@+1 {{'f' points into what '*p' owned before it was replaced [weavec-safe:stale-borrow]}}
  return f->v;
}
void qc2(R *r) {
  T *best = r->head;
  if (!best)
    return;
  T **p = &r->head;
  while (*p != best)
    p = &(*p)->next;
  *p = best->next;
  best->next = NULL;
// expected-error@+1 {{'best' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
void qc3(R *r) {
  T *best = r->head;
  if (!best)
    return;
  T **p = &r->head;
  while (*p != best)
    p = &(*p)->next;
  *p = best->next;
// expected-error@+1 {{'best' is moved to 'tdrop' while 'best->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  tdrop(best);
}
void qc4(R *r) {
  T *best = r->head;
  if (!best)
    return;
  T **p = &r->head;
// expected-error@+1 {{'*p' may be 'r->head', which may have been moved into 'best' [weavec-safe:owner-moved]}}
  while (*p && *p != best)
    p = &(*p)->next;
  tdrop(best);
}
void qc5(R *r) {
  T *best = r->head;
  if (!best)
    return;
  T **p = &r->head;
  while (*p && *p != best)
    p = &(*p)->next;
  if (*p)
    *p = best->next;
// expected-error@+1 {{'best' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  best->next = NULL;
  tdrop(best);
}
static T *WEAVEC_OWNED det1(R *r, T *n) {
  T **p = &r->head;
  while (*p && *p != n)
    p = &(*p)->next;
  if (!*p)
    return NULL;
  T *t = *p;
  *p = t->next;
  t->next = NULL;
  r->n--;
  return t;
}
static T *WEAVEC_OWNED det2(R *r, T *n) {
  T **p = &r->head;
  while (*p != n)
    p = &(*p)->next;
  *p = n->next;
  n->next = NULL;
  r->n--;
  return n;
}
int rb1(R *r, T *n) {
  T *t = det1(r, n);
  tdrop(t);
// expected-error@+1 {{'n' is used after it was released by 'det1' [weavec-safe:stale-borrow]}}
  return n->v;
}
int rb2(R *r, T *n) {
  T *t = det2(r, n);
  tdrop(t);
// expected-error@+1 {{'n' points into what 't' owned before it was moved to 'tdrop' [weavec-safe:stale-borrow]}}
  return n->v;
}
int rb3(R *r) {
  T *n = r->head;
  if (!n)
    return 0;
  T *t = det1(r, n);
  tdrop(t);
// expected-error@+1 {{'n' was taken from 'r' before the call to 'det1', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
  return n->v;
}
int rb4(R *r) {
  T *n = r->head;
  if (!n)
    return 0;
  T *t = det2(r, n);
  tdrop(t);
// expected-error@+1 {{'n' points into what 't' owned before it was moved to 'tdrop' [weavec-safe:stale-borrow]}}
  return n->v;
}
int rb5(R *r) {
  T *n = r->head;
  if (!n)
    return 0;
  T *m = n;
  T *t = det2(r, n);
  tdrop(t);
// expected-error@+1 {{'m' points into what 't' owned before it was moved to 'tdrop' [weavec-safe:stale-borrow]}}
  return m->v;
}
int rb6(R *r) {
  T *n = r->head;
  if (!n)
    return 0;
  T *t = det2(r, n);
  int v = n->v;
  tdrop(t);
  return v;
}
int rb7(R *r) {
  T *n = r->head;
  if (!n)
    return 0;
  tdrop(det2(r, n));
// expected-error@+1 {{'n' is used after it was moved to 'det2' [weavec-safe:stale-borrow]}}
  return n->v;
}
int rb8(R *r, T *n) {
  tdrop(det2(r, n));
// expected-error@+1 {{'n' is used after it was moved to 'det2' [weavec-safe:stale-borrow]}}
  return n->v;
}
int rb9(R *r, T *n) {
  T *t = det2(r, n);
  int v = n->v;
  tdrop(t);
  return v;
}
static void put(R *r, T *WEAVEC_OWNED n) {
  n->next = r->head;
  r->head = n;
  r->n++;
}
void put2(R *r, T *WEAVEC_OWNED WEAVEC_ESCAPES n);
int rc1(R *r, R *q, T *n) {
  put(q, det2(r, n));
  return n->v;
}
int rc2(R *r, R *q, T *n) {
  put2(q, det2(r, n));
  return n->v;
}
int rc4(R *r, R *q) {
  T *n = r->head;
  if (!n)
    return 0;
  T *m = n;
  T *t = det2(r, n);
  int v = m->v;
  tdrop(t);
  return v;
}
int rc5(R *r, T *n) {
// expected-error@+1 {{the result of 'det2' owns a block and is not kept in an owner [weavec-safe:owner-leak]}}
  int v = det2(r, n)->v;
  return v;
}
T *WEAVEC_OWNED rc6(R *r, T *n) { return det2(r, n); }
int rc7(R *r, T *n) {
  T *t = rc6(r, n);
  int v = n->v;
  tdrop(t);
  return v;
}
int rc8(R *r, T *n) {
  T *t = rc6(r, n);
  tdrop(t);
// expected-error@+1 {{'n' points into what 't' owned before it was moved to 'tdrop' [weavec-safe:stale-borrow]}}
  return n->v;
}
int rd1(R *r, T *n) {
  put(r, det2(r, n));
  T *h = det2(r, r->head);
  tdrop(h);
// expected-error@+1 {{'n' was taken from 'r->head' before the call to 'det2', which may release or replace what 'r->head' owns [weavec-safe:stale-borrow]}}
  return n->v;
}
void rd2(R *r) {
  T *n = r->head;
  while (n) {
    T *next = n->next;
    if (n->v) {
      T *t = det2(r, n);
      tdrop(t);
    }
    n = next;
  }
}
void rd3(R *r, R *q) {
  T *n = r->head;
  while (n) {
    T *next = n->next;
    if (n->v)
      put(q, det2(r, n));
    n = next;
  }
}
static T *WEAVEC_OWNED bad1(R *r, T *n) {
  T **p = &r->head;
  while (*p != n)
    p = &(*p)->next;
  T *x = n->next;
  *p = x;
  if (x) {
// expected-error@+1 {{'r->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    r->head = x->next;
// expected-error@+1 {{'x' points into what 'r->head' owned before it was replaced [weavec-safe:stale-borrow]}}
    x->next = NULL;
// expected-error@+1 {{'x' is given up again after it was moved into '*p' [weavec-safe:owner-moved]}}
    tdrop(x);
  }
  n->next = NULL;
  return n;
}
static T *WEAVEC_OWNED two(R *r, T *n) {
  T **p = &r->head;
  while (*p != n)
    p = &(*p)->next;
  *p = NULL;
  return n;
}
int rd4(R *r, T *n) {
  T *x = n->next;
  T *t = two(r, n);
  tdrop(t);
// expected-error@+1 {{'x' was taken from 'n' before the call to 'two', which may release or replace what 'n' owns [weavec-safe:stale-borrow]}}
  return x ? x->v : 0;
}
int rd6(R *r, T *n) {
  T *x = n->next;
  T *t = det2(r, n);
  tdrop(t);
  tdrop(r->head);
  r->head = NULL;
// expected-error@+1 {{'x' points into what 'r->head' owned before it was moved to 'tdrop' [weavec-safe:stale-borrow]}}
  return x ? x->v : 0;
}
int rd7(R *r, T *n) {
  T *k = n->kids;
  T *t = det2(r, n);
  tdrop(t);
// expected-error@+1 {{'k' was taken from 'n' before the call to 'det2', which may release or replace what 'n' owns [weavec-safe:stale-borrow]}}
  return k ? k->v : 0;
}
static void unl(R *r, T *n) {
  T **p = &r->head;
  while (*p != n)
    p = &(*p)->next;
  *p = n->next;
  n->next = NULL;
  tdrop(n);
}
int sa1(R *a, R *b) {
  T *k = a->head;
  T *j = b->head;
  if (!k || !j)
    return 0;
  unl(a, k);
  return j->v;
}
int sa2(R *a, R *b) {
  T *k = a->head;
  T *j = b->head;
  if (!k || !j)
    return 0;
  tdrop(det2(a, k));
  return j->v;
}
int sa3(R *a, R *b) {
  T *k = a->head;
  T *j = b->head;
  if (!k || !j)
    return 0;
  T *t = det2(a, k);
  int v = j->v;
  tdrop(t);
  return v;
}
int sa4(R *a) {
  T *k = a->head;
  T *j = a->head;
  if (!k || !j)
    return 0;
  T *t = det2(a, k);
  int v = j->v;
  tdrop(t);
  return v;
}
int sa5(R *a) {
  T *k = a->head;
  T *j = a->head;
  if (!k || !j)
    return 0;
  T *t = det2(a, k);
  tdrop(t);
// expected-error@+1 {{'j' points into what 't' owned before it was moved to 'tdrop' [weavec-safe:stale-borrow]}}
  return j->v;
}
int sa6(R *a) {
  T *k = a->head;
  if (!k || !k->next)
    return 0;
  T *j = k->next;
  T *t = det2(a, j);
  tdrop(t);
  return k->v;
}
int sa7(R *a, T *j) {
  T *k = a->head;
  if (!k || !j)
    return 0;
  T *t = det2(a, j);
  tdrop(t);
// expected-error@+1 {{'k' points into what 't' owned before it was moved to 'tdrop' [weavec-safe:stale-borrow]}}
  return k->v;
}
int sb1(R *a, T *j) {
  T *k = a->head;
  if (!k || !j)
    return 0;
  T *t = det2(a, j);
  int v = k->v;
  tdrop(t);
  return v;
}
int sb2(R *a, T *j) {
  char *s = NULL;
  T *k = a->head;
  if (!k || !j)
    return 0;
  T *t = det2(a, j);
  int v = k->v;
  t->next = a->head;
  a->head = t;
  (void)s;
  return v;
}
