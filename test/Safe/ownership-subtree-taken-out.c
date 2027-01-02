// A subtree that a function, or its callee, takes out of a tree, and a
// pointer that was found in the tree before (RFC 0043, amendment 320).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
typedef struct P {
  int k;
  struct P *boss;
  struct P *WEAVEC_OWNED left, *WEAVEC_OWNED right;
} P;
typedef struct T {
  P *WEAVEC_OWNED top;
  P *WEAVEC_OWNED spare;
} T;
static P *find(P *p, int k) {
  while (p && p->k != k)
    p = k < p->k ? p->left : p->right;
  return p;
}
static P *WEAVEC_OWNED cutl(P *p) {
  P *t = p->left;
  p->left = NULL;
  return t;
}
static P *WEAVEC_OWNED cut(T *t) {
  P *x = t->top;
  t->top = NULL;
  return x;
}
static P *WEAVEC_OWNED first(T *t) {
  P *x = t->top;
  if (!x)
    return NULL;
  t->top = x->right;
  x->right = NULL;
  return x;
}
static void pfree(P *WEAVEC_OWNED p);
static P *WEAVEC_OWNED cutfree(T *t) {
  P *x = t->top;
  if (!x)
    return NULL;
  t->top = x->right;
  x->right = NULL;
  pfree(x->left);
  x->left = NULL;
  return x;
}
static void pfree(P *WEAVEC_OWNED p) {
  if (!p)
    return;
  pfree(p->left);
  pfree(p->right);
  free(p);
}
int called_a(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = cut(t);
  int k = b->k;
  pfree(c);
  return k;
}
int called_b(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = cut(t);
  pfree(c);
// expected-error@+1 {{'b' points into what 'c' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
int called_c(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  pfree(cut(t));
// expected-error@+1 {{'b' was taken from 't' before the call to 'cut', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  return b->k;
}
int called_d(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = first(t);
  int k = b->k;
  pfree(t->top);
  t->top = c;
  return k;
}
int called_e(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = first(t);
  pfree(t->top);
  t->top = c;
// expected-error@+1 {{'b' points into what 't->top' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
int called_f(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = cutfree(t);
// expected-error@+1 {{'b' was taken from 't' before the call to 'cutfree', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
  int k = b->k;
  pfree(c);
  return k;
}
int called_g(T *t, P * WEAVEC_OWNED * out) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  pfree(*out);
  *out = cut(t);
  return b->k;
}
int called_h(T *t, P * WEAVEC_OWNED * out) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  pfree(*out);
  *out = cut(t);
  pfree(*out);
  *out = NULL;
// expected-error@+1 {{'b' points into what '*out' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
int called_i(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  pfree(t->spare);
  t->spare = cut(t);
  int k = b->k;
  pfree(t->spare);
  t->spare = NULL;
  return k;
}
int called_j(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  pfree(t->spare);
  t->spare = cut(t);
  pfree(t->spare);
  t->spare = NULL;
// expected-error@+1 {{'b' points into what 't->spare' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
int called_k(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c;
  if (!(c = cut(t)))
    return 0;
  P *d = c->left;
  c->left = NULL;
  pfree(c);
// expected-error@+1 {{'b' points into what 'c' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  int k = b->k;
  pfree(d);
  return k;
}
int called_l(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c;
  if (!(c = cut(t)))
    return 0;
  P *d = c->left;
  c->left = NULL;
  int k = b->k;
  pfree(c);
  pfree(d);
  return k;
}
int called_m(T *t, T *u) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = cut(t);
  pfree(u->top);
  u->top = c;
  return b->k;
}
int called_n(T *t, T *u) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = cut(t);
  pfree(u->top);
  u->top = c;
  pfree(u->top);
  u->top = NULL;
// expected-error@+1 {{'b' points into what 'u->top' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
int called_o(T *t) {
  P *b = find(t->top, 2), *q = find(t->top, 3);
  if (!b || !q)
    return 0;
  P *c = cutl(q);
  int k = b->k + q->k;
  pfree(c);
  return k;
}
int called_p(T *t) {
  P *b = find(t->top, 2), *q = find(t->top, 3);
  if (!b || !q)
    return 0;
  P *c = cutl(q);
  pfree(c);
  return q->k;
}
int called_q(T *t) {
  P *b = find(t->top, 2), *q = find(t->top, 3);
  if (!b || !q)
    return 0;
  P *c = cutl(q);
  pfree(c);
// expected-error@+1 {{'b' points into what 'c' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
int called_r(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  for (P *c; (c = first(t)) != NULL;)
    pfree(c);
// expected-error@+1 {{'b' points into what 'c' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
int called_s(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  int k = 0;
  P *c = cut(t);
  if (c) {
    k = b->k;
  }
  pfree(c);
  return k;
}
static P *WEAVEC_OWNED both(T *t, P *WEAVEC_OWNED n) {
  P *x = t->top;
  t->top = n;
  return x;
}
int called_v(T *t) {
  P *n = calloc(1, sizeof *n);
  if (!n)
    return 0;
  P *c = both(t, n);
  int k = n->k;
  pfree(c);
  pfree(t->top);
  t->top = NULL;
// expected-error@+1 {{'n' points into what 't->top' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return k + n->k;
}
int called_w(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = t->top;
  P *d = c->left;
  c->left = NULL;
  int k = b->k;
  pfree(d);
  return k;
}
int called_x(P *WEAVEC_OWNED c) {
  P *b = find(c, 2);
  if (!b) {
    pfree(c);
    return 0;
  }
  P *d = c->left;
  c->left = NULL;
  int k = b->k;
  pfree(d);
  pfree(c);
  return k;
}
int by_hand_a(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = t->top;
  P *d = c->left;
  c->left = NULL;
  int k = b->k;
  pfree(d);
  return k;
}
int by_hand_b(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = t->top;
  P *d = c->left;
  c->left = NULL;
  pfree(d);
// expected-error@+1 {{'b' points into what 'd' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
int by_hand_d(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = t->top;
  P *d = c->left;
  c->left = NULL;
  pfree(t->spare);
  t->spare = d;
  pfree(t->spare);
  t->spare = NULL;
// expected-error@+1 {{'b' points into what 't->spare' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
int by_hand_e(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *d = t->top;
  t->top = NULL;
  int k = b->k;
  pfree(d);
  return k;
}
int by_hand_f(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *d = t->top;
  t->top = NULL;
  pfree(d);
// expected-error@+1 {{'b' points into what 'd' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
int by_hand_g(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = t->top;
  P *d = c->left;
  c->left = NULL;
  P *e = d ? d->right : NULL;
  if (d)
    d->right = NULL;
  pfree(d);
// expected-error@+1 {{'b' points into what 'd' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  int k = b->k;
  pfree(e);
  return k;
}
int by_hand_h(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = t->top;
  P *d = c->left;
  c->left = NULL;
  pfree(c->right);
  c->right = d;
// expected-error@+1 {{'b' points into what 't->top->right' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
int by_hand_i(T *t) {
  P *b = find(t->top->left, 2);
  if (!b)
    return 0;
  P *c = t->top;
  P *d = c->left;
  c->left = NULL;
  pfree(c->right);
  c->right = d;
  return b->k;
}
int by_hand_j(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = t->top;
  P *d = c->left;
  c->left = c->right;
  c->right = d;
  return b->k;
}
int by_hand_k(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = t->top;
  P *d = c->left;
  c->left = c->right;
  c->right = NULL;
  int n = b->k;
  pfree(d);
  return n;
}
int by_hand_l(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = t->top;
  P *d = c->left;
  c->left = c->right;
  c->right = NULL;
  pfree(d);
// expected-error@+1 {{'b' points into what 'd' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
int by_hand_m(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = t->top;
  P *d = c->left;
  c->left = calloc(1, sizeof *d);
  pfree(d);
// expected-error@+1 {{'b' points into what 'd' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
int by_hand_o(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return 0;
  P *c = t->top;
  P *d = c->left;
  c->left = NULL;
  if (!d)
    return 0;
  P *e = d->right;
  d->right = NULL;
  pfree(d);
  pfree(t->spare);
  t->spare = e;
// expected-error@+1 {{'b' points into what 'd' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
int by_hand_q(T *t) {
  P *b = find(t->top, 2);
  P *c = t->top;
  if (!b || !c)
    return 0;
  for (P *d; (d = c->left) != NULL;) {
    c->left = d->left;
    d->left = NULL;
    pfree(d);
  }
// expected-error@+1 {{'b' points into what 'd' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
int by_hand_r(T *t, int k) {
  P *b = find(t->top, 2);
  P *c = t->top;
  if (!b || !c)
    return 0;
  P *d = k ? c->left : c->right;
  if (k)
    c->left = NULL;
  else
    c->right = NULL;
  pfree(d);
// expected-error@+1 {{'b' points into what 'd' owned before it was moved to 'pfree' [weavec-safe:stale-borrow]}}
  return b->k;
}
static void attach(P *boss, P *WEAVEC_OWNED p) {
  pfree(boss->left);
  boss->left = p;
}
int beside(T *t) {
  P *b = find(t->top, 2), *q = find(t->top, 3);
  if (!b || !q)
    return 0;
  P *c = cutl(q);
// expected-error@+1 {{'c' is moved to 'attach' (argument 2), and 'b' (argument 1) may point into it [weavec-safe:owner-moved]}}
  attach(b, c);
// expected-error@+1 {{'b' points into what 'c' owned before it was moved to 'attach' [weavec-safe:stale-borrow]}}
  return b->k;
}
int found_again(T *t) {
  P *q = find(t->top, 3);
  if (!q)
    return 0;
  P *c = cutl(q);
  P *b = find(t->top, 2);
  if (!b) {
    pfree(c);
    return 0;
  }
  attach(b, c);
  return b->k;
}
void below_itself_a(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return;
  P *c = t->top->left;
  t->top->left = NULL;
  pfree(b->left);
// expected-error@+1 {{'c' may be stored in its own block, as 'b' may point into it [weavec-safe:owner-leak]}}
  b->left = c;
}
void below_itself_b(T *t) {
  P *b = find(t->top, 2);
  if (!b)
    return;
  P *c = cut(t);
  pfree(b->left);
// expected-error@+1 {{'c' may be stored in its own block, as 'b' may point into it [weavec-safe:owner-leak]}}
  b->left = c;
}
void below_itself_d(T *t) {
  P *b = find(t->top, 2);
  P *q = find(t->top, 4);
  if (!b || !q || b == q)
    return;
  P *c = q->left;
  q->left = NULL;
  pfree(b->left);
// expected-error@+1 {{'c' may be stored in its own block, as 'b' may point into it [weavec-safe:owner-leak]}}
  b->left = c;
}
