// RFC 0043 amendment 245: what a call that takes a node out of a list, or
// changes what one node owns, leaves alone: the locals that are above it, and
// not those that may point into the same block.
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
static void unlink_(R *r, T *n) {
  T **p = &r->head;
  while (*p && *p != n)
    p = &(*p)->next;
  if (*p) {
    *p = n->next;
    n->next = NULL;
    tdrop(n);
    r->n--;
  }
}
static T *tail(T *n) {
  while (n->next)
    n = n->next;
  return n;
}
int b1(R *r) {
  T *n = r->head;
  if (!n)
    return 0;
  T *x = tail(n);
  unlink_(r, x);
// expected-error@+1 {{'n' may point into what 'x' owned before the call to 'unlink_', which may release or replace it [weavec-safe:stale-borrow]}}
  return n->v;
}
int b2(R *r) {
  T *n = r->head;
  if (!n)
    return 0;
  T **p = &n->next;
  unlink_(r, n);
// expected-error@+1 {{'p' points into what 'r->head' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return *p != NULL;
}
int b3(R *r, int c) {
  T *n = r->head;
  if (!n || !n->next)
    return 0;
  T *x = c ? n : n->next;
  unlink_(r, x);
// expected-error@+1 {{'n' may point into what 'x' owned before the call to 'unlink_', which may release or replace it [weavec-safe:stale-borrow]}}
  return n->v;
}
int b4(R *r, int c) {
  T *j = NULL;
  T *n = r->head;
  if (!n)
    return 0;
  if (c)
    j = n;
  unlink_(r, n);
// expected-error@+1 {{'j' points into what 'r->head' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int b5(R *r, int c) {
  T *j = NULL;
  T *n = r->head;
  if (!n)
    return 0;
  if (c)
    j = n;
  T *m = n;
  unlink_(r, m);
// expected-error@+1 {{'j' points into what 'r->head' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int b6(R *r, int c) {
  T *j = NULL;
  for (T *n = r->head; n; n = n->next)
    if (n->v > c)
      j = n;
  T *n = r->head;
  while (n) {
    T *x = n->next;
    if (n->v > c)
      unlink_(r, n);
    n = x;
  }
// expected-error@+1 {{'j' points into what 'r->head' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int b7(R *r) {
  T *p = r->head;
  if (!p)
    return 0;
  int *v = &p->v;
  unlink_(r, p);
// expected-error@+1 {{'v' points into what 'r->head' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return *v;
}
int a1(R *r) {
  T *n = r->head;
  if (!n)
    return 0;
  T *x = n->next;
  if (!x)
    return 0;
  unlink_(r, x);
  return n->v;
}
int a2(R *r, int c) {
  T *j = NULL;
  T *n = r->head;
  if (!n)
    return 0;
  if (c)
    j = n;
  n = n->next;
  if (n)
    unlink_(r, n);
  return j ? j->v : 0;
}
int a3(R *r, int c) {
  T *j = NULL;
  for (T *n = r->head; n;) {
    T *x = n->next;
    if (n->v > c)
      j = n;
    else
      unlink_(r, n);
    n = x;
  }
  return j ? j->v : 0;
}
int a4(R *r) {
  T *j = NULL;
  for (T *n = r->head; n;) {
    T *x = n->next;
    if (!j)
      j = n;
    else
      unlink_(r, n);
    n = x;
  }
  return j ? j->v : 0;
}
int b8(R *r, int c) {
  T *j = NULL;
  for (T *n = r->head; n;) {
    T *x = n->next;
    if (n->v > c)
      j = x;
    else
      unlink_(r, n);
    n = x;
  }
// expected-error@+1 {{'j' points into what 'r->head->next' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int b9(R *r, int c) {
  T *n = r->head;
  if (!n)
    return 0;
  T *x = n->next;
  T *j = n;
  if (c)
    j = x;
  if (x)
    unlink_(r, x);
// expected-error@+1 {{'j' points into what 'r->head' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int c1(R *r) {
  T *n = r->head;
  if (!n)
    return 0;
  T *x = n->next;
  T *j = n;
  n = x;
  T *k = n;
  if (k)
    unlink_(r, k);
  return j ? j->v : 0;
}
int c2(R *r) {
  T *n = r->head;
  if (!n)
    return 0;
  T *x = n->next;
  T *j = x;
  n = x;
  T *k = n;
  if (k)
    unlink_(r, k);
// expected-error@+1 {{'j' points into what 'r->head->next' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int c3(R *r) {
  T *best = r->head;
  if (!best)
    return 0;
  T *n = r->head;
  n = n->next;
  if (n)
    unlink_(r, n);
  return best->v;
}
int c4(R *r) {
  T *best = r->head;
  if (!best)
    return 0;
  T *n = r->head;
  unlink_(r, n);
// expected-error@+1 {{'best' points into what 'r->head' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return best->v;
}
int c5(R *r) {
  T *best = r->head;
  if (!best)
    return 0;
  T *n = r->head;
  if (r->n)
    n = n->next;
  if (n)
    unlink_(r, n);
// expected-error@+1 {{'best' points into what 'r->head' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return best->v;
}
int c6(R *r) {
  T *best = r->head;
  if (!best)
    return 0;
  best = best->kids;
  if (!best)
    return 0;
  T *n = r->head;
  T *m = n->kids;
  unlink_(r, n);
// expected-error@+1 {{'best' was taken from '*r->head' before the call to 'unlink_', which may release or replace what '*r->head' owns [weavec-safe:stale-borrow]}}
  return best->v;
}
int c7(R *r, int c) {
  T *best = r->head;
  if (!best)
    return 0;
  for (T *n = r->head; n;) {
    T *x = n->next;
    if (n->v > c)
      best = n;
    else if (n != best)
      unlink_(r, n);
    n = x;
  }
  return best->v;
}
int c8(R *r, int c) {
  T *best = r->head;
  if (!best)
    return 0;
  T *n = best->next;
  if (!n)
    return 0;
  T *x = n->next;
  unlink_(r, n);
  if (x)
    unlink_(r, x);
  return best->v;
}
int c9(R *r, int c) {
  T *best = r->head;
  if (!best)
    return 0;
  T *n = best->next;
  if (!n)
    return 0;
  T *x = n->next;
  if (c)
    best = x;
  unlink_(r, n);
  if (x)
    unlink_(r, x);
// expected-error@+1 {{'best' was taken from '*r->head->next' before the call to 'unlink_', which may release or replace what '*r->head->next' owns [weavec-safe:stale-borrow]}}
  return best ? best->v : 0;
}
int d1(R *r, int c) {
  T *best = r->head;
  if (!best)
    return 0;
  T *n = best->next;
  if (!n)
    return 0;
  T *x = n->next;
  unlink_(r, n);
  T *y = x ? x->next : NULL;
  if (c)
    best = x;
  unlink_(r, x ? x : best);
// expected-error@+1 {{'best' was taken from 'r->head->next->next' before the call to 'unlink_', which may release or replace what 'r->head->next->next' owns [weavec-safe:stale-borrow]}}
  return best ? best->v : 0;
}
int pc1(R *a) {
  T *j = a->head;
  if (!j)
    return 0;
  T *k = a->head;
  unlink_(a, k);
// expected-error@+1 {{'j' points into what 'a->head' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return j->v;
}
int pc2(R *a) {
  T *j = a->head;
  if (!j)
    return 0;
  T *k;
  k = a->head;
  unlink_(a, k);
// expected-error@+1 {{'j' points into what 'a->head' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return j->v;
}
int pc3(R *a) {
  T *j = a->head;
  if (!j)
    return 0;
  T *k = j->next;
  k = a->head;
  unlink_(a, k);
// expected-error@+1 {{'j' points into what 'a->head' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return j->v;
}
int pc4(R *a) {
  T *j = a->head;
  if (!j)
    return 0;
  T *k = j->next;
  a->n++;
  k = a->head;
  a->n++;
  unlink_(a, k);
// expected-error@+1 {{'j' points into what 'a->head' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return j->v;
}
int pc5(R *a) {
  T *j = a->head;
  if (!j)
    return 0;
  T *k = j->next;
  if (a->n)
    k = a->head;
  unlink_(a, k);
// expected-error@+1 {{'j' points into what 'a->head' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return j->v;
}
int pc6(R *a) {
  T *j = a->head;
  if (!j)
    return 0;
  T *k = j->next;
  if (k)
    unlink_(a, k);
  k = a->head;
  unlink_(a, k);
// expected-error@+1 {{'j' points into what 'a->head' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return j->v;
}
int pc7(R *a) {
  T *j = a->head;
  if (!j)
    return 0;
  T *k = a->head;
  k = k->next;
  k = a->head;
  unlink_(a, k);
// expected-error@+1 {{'j' points into what 'a->head' owned before it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return j->v;
}
int qa1(R *r) {
  T *best = NULL;
  for (T *n = r->head; n; n = n->next) {
    if (r->n)
      best = n;
    tdrop(n->kids);
    n->kids = NULL;
  }
  return best ? best->v : 0;
}
int qa2(R *r) {
  T *best = NULL;
  T *n = r->head;
  if (!n)
    return 0;
  if (r->n)
    best = n;
  tdrop(n->kids);
  n->kids = NULL;
  return best ? best->v : 0;
}
int qa3(R *r) {
  T *best = r->head;
  if (!best)
    return 0;
  for (T *n = r->head; n; n = n->next) {
    if (r->n)
      best = n;
    tdrop(n->kids);
    n->kids = NULL;
  }
  return best ? best->v : 0;
}
int qa4(R *r) {
  T *best = r->head;
  if (!best)
    return 0;
  for (T *n = best->next; n; n = n->next) {
    tdrop(n->kids);
    n->kids = NULL;
  }
  return best ? best->v : 0;
}
int qa5(R *r) {
  T *best = NULL;
  T *n = r->head;
  if (!n)
    return 0;
  n = n->next;
  if (!n)
    return 0;
  if (r->n)
    best = n;
  tdrop(n->kids);
  n->kids = NULL;
  return best ? best->v : 0;
}
int qa6(R *r) {
  T *best = NULL;
  T *n = r->head;
  while (n && n->v)
    n = n->next;
  if (!n)
    return 0;
  if (r->n)
    best = n;
  tdrop(n->kids);
  n->kids = NULL;
  return best ? best->v : 0;
}
int qa7(R *r) {
  T *n = r->head;
  while (n && n->v)
    n = n->next;
  if (!n)
    return 0;
  T *best = n;
  tdrop(n->kids);
  n->kids = NULL;
  return best->v;
}
int qb1(R *r) {
  T *best = NULL;
  for (T *n = r->head; n; n = n->next) {
    if (r->n)
      best = n->kids;
    tdrop(n->kids);
    n->kids = NULL;
  }
// expected-error@+1 {{'best' points into what 'r->head->kids' owned before it was moved to 'tdrop' [weavec-safe:stale-borrow]}}
  return best ? best->v : 0;
}
int qb3(R *r) {
  T *best = NULL;
  for (T *n = r->head; n; n = n->next) {
    if (r->n)
      best = n->next;
    tdrop(n->next);
    n->next = NULL;
  }
// expected-error@+1 {{'best' points into what 'r->head->next' owned before it was moved to 'tdrop' [weavec-safe:stale-borrow]}}
  return best ? best->v : 0;
}
int qb4(R *r) {
  T *best = NULL;
  for (T *n = r->head; n; n = n->next) {
    best = n;
  }
  tdrop(r->head);
  r->head = NULL;
// expected-error@+1 {{'best' points into what 'r->head' owned before it was moved to 'tdrop' [weavec-safe:stale-borrow]}}
  return best ? best->v : 0;
}
int qb5(R *r) {
  T *n = r->head;
  if (!n)
    return 0;
  T *best = n;
  r->head = n->next;
  n->next = NULL;
  tdrop(n);
// expected-error@+1 {{'best' points into what 'n' owned before it was moved to 'tdrop' [weavec-safe:stale-borrow]}}
  return best->v;
}
int qb6(R *r) {
  T *n = r->head;
  if (!n)
    return 0;
  T *m = n->kids;
  if (!m)
    return 0;
  T *best = m;
  tdrop(n->kids);
  n->kids = NULL;
// expected-error@+1 {{'best' points into what 'r->head->kids' owned before it was moved to 'tdrop' [weavec-safe:stale-borrow]}}
  return best->v;
}
int qb7(R *r) {
  T *n = r->head;
  if (!n)
    return 0;
  T *m = n->kids;
  if (!m)
    return 0;
  T *best = m;
  m = m->next;
  if (m) {
    tdrop(m->kids);
    m->kids = NULL;
  }
  return best->v;
}
