// RFC 0043 amendment 244: what was after a node that a function takes out
// with all below it.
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
static void tremove2(R *l, T *n) {
  for (T **p = &l->head; *p; p = &(*p)->next)
    if (*p == n) {
      *p = n->next;
      tdrop(n->kids);
      free(n);
      return;
    }
}
int a1(R *r) {
  int c = 0;
  T *n = r->head;
  while (n) {
    T *x = n->next;
    if (n->v < 0) {
      tremove(r, n);
      c++;
    }
    n = x;
  }
  return c;
}
int a2(R *r) {
  int c = 0;
  T *n = r->head;
  while (n) {
    T *x = n->next;
    if (n->v < 0) {
      tremove2(r, n);
      c++;
    }
    n = x;
  }
  return c;
}
static void tree_free(T *WEAVEC_OWNED n) {
  if (!n)
    return;
  tree_free(n->kids);
  tree_free(n->next);
  free(n);
}
static void tremove3(R *l, T *n) {
  for (T **p = &l->head; *p; p = &(*p)->next)
    if (*p == n) {
      *p = n->next;
      n->next = NULL;
      tree_free(n);
      return;
    }
}
int a3(R *r) {
  int c = 0;
  for (T *n = r->head, *x; n; n = x) {
    x = n->next;
    if (n->v < 0) {
      tremove3(r, n);
      c++;
    }
  }
  return c;
}
static void w1(R *l, T *n) {
  for (T **p = &l->head; *p; p = &(*p)->next)
    if (*p == n) {
      T *x = n->next;
      if (x && x->v == 3) {
        n->next = x->next;
        x->next = NULL;
        tdrop(x);
      }
      *p = n->next;
      tdrop(n->kids);
      free(n);
      return;
    }
}
int b1(R *r) {
  int c = 0;
  T *n = r->head;
  while (n) {
    T *x = n->next;
    if (n->v < 0) {
      w1(r, n);
      c++;
    }
// expected-error@+1 {{'x' was taken from '*r->head' before the call to 'w1', which may release or replace what '*r->head' owns [weavec-safe:stale-borrow]}}
    n = x;
  }
  return c;
}
static void w2(R *l, T *n) {
  for (T **p = &l->head; *p; p = &(*p)->next)
    if (*p == n) {
      *p = n->next;
      n->next = NULL;
      tdrop(n);
      tdrop(l->head);
      l->head = NULL;
      return;
    }
}
int b2(R *r) {
  int c = 0;
  T *n = r->head;
  while (n) {
    T *x = n->next;
    if (n->v < 0) {
      w2(r, n);
      c++;
    }
// expected-error@+1 {{'x' was taken from 'r' before the call to 'w2', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
    n = x;
  }
  return c;
}
int b3(R *r) {
  int c = 0;
  T *n = r->head;
  while (n) {
    T *x = n->kids;
    if (n->v < 0) {
      tremove2(r, n);
      c++;
    }
// expected-error@+1 {{'x' was taken from '*r->head' before the call to 'tremove2', which may release or replace what '*r->head' owns [weavec-safe:stale-borrow]}}
    n = x;
  }
  return c;
}
static void w4(R *l, T *n) {
  for (T **p = &l->head; *p; p = &(*p)->next)
    if (*p == n) {
      T *k = n->kids;
      n->kids = NULL;
      *p = n->next;
      n->next = NULL;
      if (*p) {
        tdrop((*p)->next);
        (*p)->next = NULL;
      }
      tdrop(k);
      free(n);
      return;
    }
}
int b4(R *r) {
  int c = 0;
  T *n = r->head;
  while (n) {
    T *x = n->next;
    T *y = x ? x->next : NULL;
    if (n->v < 0) {
      w4(r, n);
      c++;
    }
    if (y)
// expected-error@+1 {{'y' was taken from 'r' before the call to 'w4', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
      c += y->v;
// expected-error@+1 {{'x' was taken from 'r' before the call to 'w4', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
    n = x;
  }
  return c;
}
static void w5(R *l, T *n) {
  if (l->head == n) {
    T *k = n->kids;
    n->kids = NULL;
    l->head = n->next;
    n->next = NULL;
    T *q = l->head;
    if (q) {
      l->head = q->next;
      q->next = NULL;
      tdrop(q);
    }
    tdrop(k);
    free(n);
  }
}
int b5(R *r) {
  int c = 0;
  T *n = r->head;
  while (n) {
    T *x = n->next;
    if (n->v < 0) {
      w5(r, n);
      c++;
    }
// expected-error@+1 {{'x' was taken from 'r' before the call to 'w5', which may release or replace what 'r' owns [weavec-safe:stale-borrow]}}
    n = x;
  }
  return c;
}
static void w6(R *l, T *n) {
  for (T **p = &l->head; *p; p = &(*p)->next)
    if (*p == n) {
      T *x = n->next;
      n->next = NULL;
      *p = x;
      T *k = n->kids;
      n->kids = NULL;
      if (x) {
        tdrop(x->kids);
        x->kids = NULL;
      }
      tdrop(k);
      free(n);
      return;
    }
}
int b6(R *r) {
  int c = 0;
  T *n = r->head;
  while (n) {
    T *x = n->next;
    T *z = x ? x->kids : NULL;
    if (n->v < 0) {
      w6(r, n);
      c++;
    }
    if (z)
// expected-error@+1 {{'z' was taken from '*r->head' before the call to 'w6', which may release or replace what '*r->head' owns [weavec-safe:stale-borrow]}}
      c += z->v;
// expected-error@+1 {{'x' was taken from '*r->head' before the call to 'w6', which may release or replace what '*r->head' owns [weavec-safe:stale-borrow]}}
    n = x;
  }
  return c;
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
static T *find(const R *r, int v) {
  for (T *n = r->head; n; n = n->next)
    if (n->v == v)
      return n;
  return NULL;
}
T *get(const R *r);
int e1(R *r) {
  T *n = r->head;
  if (!n)
    return 0;
  T *x = n->next;
  unlink_(r, n);
  return x ? x->v : -1;
}
int e2(R *r, int v) {
  T *n = find(r, v);
  if (!n)
    return 0;
  T *x = n->next;
  unlink_(r, n);
  return x ? x->v : -1;
}
int e3(R *r, int v) {
  T *n = r->head;
  while (n && n->v != v)
    n = n->next;
  if (!n)
    return 0;
  T *x = n->next;
  unlink_(r, n);
  return x ? x->v : -1;
}
int e4(R *r, int v) {
  T *n = get(r);
  if (!n)
    return 0;
  T *x = n->next;
  unlink_(r, n);
  return x ? x->v : -1;
}
static void cutnext(R *r, T *n) {
  T *x = n->next;
  n->next = NULL;
  tdrop(x);
  (void)r;
}
int f1(R *r, int v) {
  T *n = find(r, v);
  if (!n)
    return 0;
  T *x = n->next;
// expected-error@+1 {{'r' and 'n' overlap, and 'cutnext' may change owners through argument 2 [weavec-safe:call-alias]}}
  cutnext(r, n);
// expected-error@+1 {{'x' was taken from 'n' before the call to 'cutnext', which may release or replace what 'n' owns [weavec-safe:stale-borrow]}}
  return x ? x->v : -1;
}
static void movenext(R *r, T *n) {
  T *x = n->next;
  n->next = NULL;
  if (x) {
    T *t = x;
    while (t->next)
      t = t->next;
    t->next = r->head;
    r->head = x;
  }
}
int f2(R *r, R *o, int v) {
  T *n = find(r, v);
  if (!n)
    return 0;
  T *x = n->next;
  movenext(o, n);
  return x ? x->v : -1;
}
int f3(R *r, R *o, int v) {
  T *n = find(r, v);
  if (!n)
    return 0;
  T *x = n->next;
  movenext(o, n);
  tdrop(o->head);
  o->head = NULL;
// expected-error@+1 {{'x' points into what 'o->head' owned before it was moved to 'tdrop' [weavec-safe:stale-borrow]}}
  return x ? x->v : -1;
}
int f5(R *r, int v) {
  T *n = find(r, v);
  if (!n)
    return 0;
  T *x = n->next;
  unlink_(r, n);
  tdrop(r->head);
  r->head = NULL;
// expected-error@+1 {{'x' points into what 'r->head' owned before it was moved to 'tdrop' [weavec-safe:stale-borrow]}}
  return x ? x->v : -1;
}
int f6(R *r, int v) {
  T *n = find(r, v);
  if (!n)
    return 0;
  T *x = n->next;
  unlink_(r, n);
  if (x)
    unlink_(r, x);
// expected-error@+1 {{'x' is used after it was released by 'unlink_' [weavec-safe:stale-borrow]}}
  return x ? x->v : -1;
}
