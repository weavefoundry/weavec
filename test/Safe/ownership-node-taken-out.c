// RFC 0043 amendment 243: what may be the node that a function takes out of
// its list.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct N {
  struct N *WEAVEC_OWNED next;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
  int v;
} N;
typedef struct L {
  N *WEAVEC_OWNED head;
  N *cur;
  int n;
} L;
static void removen(L *l, N *n) {
  for (N **p = &l->head; *p; p = &(*p)->next)
    if (*p == n) {
      N *x = n->next;
      n->next = NULL;
      *p = x;
      free(n->name);
      free(n);
      return;
    }
}
int a1(L *a, N *k) {
  N *j = a->head;
  removen(a, k);
// expected-error@+1 {{'j' points into what 'a->head' owned before it was released by 'removen' [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int a2(L *a, N *k) {
  int *j = &a->head->v;
  removen(a, k);
// expected-error@+1 {{'j' points into what 'a->head' owned before it was released by 'removen' [weavec-safe:stale-borrow]}}
  return *j;
}
int a3(L *a, N *k) {
  const char *s = a->head->name;
  removen(a, k);
// expected-error@+1 {{'s' points into what 'a->head->name' owned before it was released by 'removen' [weavec-safe:stale-borrow]}}
  return s ? s[0] : 0;
}
int a4(L *a, N *k) {
  N *j = a->head;
  if (j != k) {
    removen(a, k);
    return j ? j->v : 0;
  }
  return 0;
}
int a5(L *a, N *k) {
  N *j = a->head;
  if (j == k)
    return 0;
  removen(a, k);
  return j ? j->v : 0;
}
int a6(L *a) {
  N *n;
  int c = 0;
  while ((n = a->head) != NULL) {
    removen(a, n);
    c++;
  }
  return c;
}
int a7(L *a, int v) {
  for (N *n = a->head; n; n = n->next)
    if (n->v == v) {
      removen(a, n);
      return 1;
    }
  return 0;
}
int a8(L *a, int v) {
  N *n = a->head;
  while (n) {
    N *x = n->next;
    if (n->v == v)
      removen(a, n);
    n = x;
  }
  return 0;
}
int a9(L *a, L *b, N *k) {
  N *j = b->head;
  removen(a, k);
// expected-error@+1 {{'j' points into what 'b->head' owned before it was released by 'removen' [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int b1(L *a) {
  N *j = a->head;
  if (!j)
    return 0;
  N *k = j->next;
  if (k)
    removen(a, k);
  return j->v;
}
int b2(L *a) {
  N *j = a->head;
  if (!j || !j->next)
    return 0;
  N *k = j->next;
  removen(a, j);
  return k->v;
}
int b3(L *a, N *k) {
  L *m = a;
  int n = m->n;
  removen(a, k);
  return m->n + n;
}
typedef struct G {
  L *WEAVEC_OWNED l;
  N *WEAVEC_OWNED spare;
} G;
int b4(G *g, N *k) {
  L *m = g->l;
  removen(m, k);
  return m->n;
}
int b5(G *g, N *k) {
  N *s = g->spare;
  removen(g->l, k);
// expected-error@+1 {{'s' points into what 'g->spare' owned before it was released by 'removen' [weavec-safe:stale-borrow]}}
  return s ? s->v : 0;
}
int b6(G *g) {
  N *s = g->spare;
  N *k = g->l->head;
  if (k)
    removen(g->l, k);
  return s ? s->v : 0;
}
int b7(L *a, N *k) {
  N *j = a->head;
  int v = j ? j->v : 0;
  removen(a, k);
  j = a->head;
  return v + (j ? j->v : 0);
}
int c1(L *a, N *k, int c) {
  N *j = a->head;
  if (j != k)
    j = a->head;
  if (c)
    removen(a, k);
// expected-error@+1 {{'j' points into what 'a->head' owned before it was released by 'removen' [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int c2(L *a, N *k, int c) {
  N *j = a->head;
  if (j == k)
    c = 1;
  removen(a, k);
// expected-error@+1 {{'j' points into what 'a->head' owned before it was released by 'removen' [weavec-safe:stale-borrow]}}
  return j ? j->v : 0;
}
int c3(L *a, N *k, N *m) {
  N *j = a->head;
  if (j != k) {
    k = m;
    removen(a, k);
// expected-error@+1 {{'j' points into what 'a->head' owned before it was released by 'removen' [weavec-safe:stale-borrow]}}
    return j ? j->v : 0;
  }
  return 0;
}
int c5(L *a) {
  N *j = a->head;
  if (!j)
    return 0;
  N *k = j->next;
  if (k)
    removen(a, k);
  k = a->head;
  removen(a, k);
// expected-error@+1 {{'j' points into what 'a->head' owned before it was released by 'removen' [weavec-safe:stale-borrow]}}
  return j->v;
}
int c6(L *a, N *k) {
  for (N *j = a->head; j; j = j->next)
    if (j != k && j->v == k->v) {
      removen(a, k);
      return j->v;
    }
  return 0;
}
int c7(L *a) {
  for (N *j = a->head; j; j = j->next)
    for (N *k = j->next; k; k = k->next)
      if (k->v == j->v) {
        removen(a, k);
        return j->v;
      }
  return 0;
}
int c8(L *a) {
  for (N *j = a->head; j; j = j->next)
    for (N *k = a->head; k; k = k->next)
      if (k->v == j->v) {
        removen(a, k);
// expected-error@+1 {{'j' may point into what 'k' owned before the call to 'removen', which may release or replace it [weavec-safe:stale-borrow]}}
        return j->v;
      }
  return 0;
}
typedef struct T {
  struct T *WEAVEC_OWNED next;
  struct T *WEAVEC_OWNED kids;
  int v;
} T;
typedef struct R {
  T *WEAVEC_OWNED head;
} R;
static void tdrop(T *WEAVEC_OWNED n) {
  while (n) {
    T *x = n->next;
    tdrop(n->kids);
    free(n);
    n = x;
  }
}
static void tremove(R *l, T *n) {
  for (T **p = &l->head; *p; p = &(*p)->next)
    if (*p == n) {
      T *x = n->next;
      n->next = NULL;
      *p = x;
      tdrop(n);
      return;
    }
}
int d2(R *r, T *k) {
  T *j = r->head;
  j = j->kids;
  if (j != k) {
    tremove(r, k);
// expected-error@+1 {{'j' points into what 'r->head->kids' owned before it was released by 'tremove' [weavec-safe:stale-borrow]}}
    return j ? j->v : 0;
  }
  return 0;
}
static void tremove2(R *l, T *n) {
  for (T **p = &l->head; *p; p = &(*p)->next)
    if (*p == n) {
      *p = n->next;
      n->next = NULL;
      tdrop(n->kids);
      n->kids = NULL;
      free(n);
      return;
    }
}
int d3(R *r, T *k) {
  T *j = r->head;
  if (!j)
    return 0;
  j = j->kids;
  if (j != k) {
    tremove2(r, k);
// expected-error@+1 {{'j' points into what 'r->head->kids' owned before it was released by 'tremove2' [weavec-safe:stale-borrow]}}
    return j ? j->v : 0;
  }
  return 0;
}
int d4(R *r, T *k) {
  T *j = r->head;
  if (j != k) {
    tremove2(r, k);
// expected-error@+1 {{'j' points into what 'r->head' owned before it was released by 'tremove2' [weavec-safe:stale-borrow]}}
    return j ? j->v : 0;
  }
  return 0;
}
int d6(R *r, T *k) {
  T *x = k->kids;
  tremove2(r, k);
// expected-error@+1 {{'x' was taken from 'k' before the call to 'tremove2', which may release or replace what 'k' owns [weavec-safe:stale-borrow]}}
  return x ? x->v : 0;
}
