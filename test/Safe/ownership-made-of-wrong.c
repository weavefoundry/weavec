// RFC 0043 amendment 241: the same where the function does more, or its
// caller releases what it returned.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct E {
  int op;
  struct E *WEAVEC_OWNED l, *WEAVEC_OWNED r;
  struct E *up;
} E;
void e_free(E *WEAVEC_OWNED e);
static E *WEAVEC_OWNED bin(int op, E *WEAVEC_OWNED l, E *WEAVEC_OWNED r) {
  E *e = calloc(1, sizeof *e);
  if (!e)
    abort();
  e->op = op;
  e->l = l;
  e->r = r;
  return e;
}
static E *WEAVEC_OWNED bin0(int op, E *WEAVEC_OWNED l, E *WEAVEC_OWNED r) {
  E *e = calloc(1, sizeof *e);
  if (!e) {
    e_free(l);
    e_free(r);
    return NULL;
  }
  e->op = op;
  e->l = l;
  e->r = r;
  return e;
}
static E *WEAVEC_OWNED binu(int op, E *WEAVEC_OWNED l, E *WEAVEC_OWNED r) {
  E *e = calloc(1, sizeof *e);
  if (!e)
    abort();
  e->op = op;
  e->l = l;
  e->r = r;
  if (l)
    l->up = e;
  if (r)
    r->up = e;
  return e;
}
E *WEAVEC_OWNED lit(int v) {
  E *e = calloc(1, sizeof *e);
  if (!e)
    abort();
  e->op = v;
  return e;
}
struct S {
  E *WEAVEC_OWNED top;
  E *cur;
};
static E *WEAVEC_OWNED swap1(int op, E *WEAVEC_OWNED l, E *WEAVEC_OWNED r) {
  E *e = bin(op, l, r);
  E *t = e->l;
  e->l = e->r;
  e->r = t;
  return e;
}
static E *WEAVEC_OWNED eats(int op, E *WEAVEC_OWNED l) {
  E *e = bin(op, l, NULL);
  e_free(e->l);
  e->l = NULL;
  return e;
}
static E *WEAVEC_OWNED some(int op, E *WEAVEC_OWNED l) {
  E *e = lit(op);
  if (op > 3)
    e->l = l;
  else
    e_free(l);
  return e;
}
static E *WEAVEC_OWNED same(E *WEAVEC_OWNED l) { return l; }
static E *WEAVEC_OWNED fold(int op, E *WEAVEC_OWNED l, E *WEAVEC_OWNED r) {
  if (!l || !r) {
    e_free(l);
    e_free(r);
    return NULL;
  }
  if (l->op == 0) {
    e_free(l);
    return r;
  }
  return bin(op, l, r);
}
static E *WEAVEC_OWNED deep(int op, E *WEAVEC_OWNED l) {
  E *e = bin(op, bin(op, l, NULL), NULL);
  return e;
}
static void put(struct S *s, E *WEAVEC_OWNED e) {
  e_free(s->top);
  s->top = e;
}
int c2(void) {
  E *l = lit(1);
  E *b = eats('+', l);
// expected-error@+1 {{'l' is used after it was moved to 'eats' [weavec-safe:owner-moved]}}
  int v = l->op;
  e_free(b);
  return v;
}
int c3(void) {
  E *l = lit(1);
  E *b = some(4, l);
// expected-error@+1 {{'l' is used after it was moved to 'some' [weavec-safe:owner-moved]}}
  int v = l->op;
  e_free(b);
  return v;
}
int c4(void) {
  E *l = lit(1);
  E *b = same(l);
  int v = l->op;
  e_free(b);
  return v;
}
int c5(void) {
  E *l = lit(1);
  E *b = fold('+', l, lit(2));
// expected-error@+1 {{'l' is used after it was moved to 'fold' [weavec-safe:owner-moved]}}
  int v = b ? l->op : 0;
  e_free(b);
  return v;
}
int c6(void) {
  E *l = lit(1);
  E *b = deep('+', l);
  int v = l->op;
  e_free(b);
  return v;
}
int c7(struct S *s) {
  E *l = lit(1);
  put(s, bin('+', l, NULL));
  s->cur = l;
  return l->op;
}
int c8(struct S *s) {
  E *l = lit(1);
  put(s, bin('+', l, NULL));
  put(s, NULL);
// expected-error@+1 {{'l' was taken from 's' before the call to 'put', which may release or replace what 's' owns [weavec-safe:stale-borrow]}}
  return l->op;
}
int d1(struct S *s) {
  E *l = lit(1);
  E *b = bin('+', l, NULL);
  put(s, b);
  e_free(s->top);
  s->top = NULL;
// expected-error@+1 {{'l' points into what 'b' owned before it was moved to 'put' [weavec-safe:stale-borrow]}}
  return l->op;
}
int d2(struct S *s) {
  E *l = lit(1);
  l = bin('+', l, NULL);
  int v = l->op;
  e_free(l);
  return v;
}
int d3(struct S *s, int n) {
  E *l = lit(1);
  E *first = l;
  while (n--)
    l = bin('+', l, NULL);
  int v = first->op;
  e_free(l);
  return v;
}
int d4(struct S *s, int n) {
  E *l = lit(1);
  E *first = l;
  while (n--)
    l = bin('+', l, NULL);
  e_free(l);
// expected-error@+1 {{'first' points into what 'l' owned before it was moved to 'e_free' [weavec-safe:stale-borrow]}}
  return first->op;
}
int d5(void) {
  E *l = lit(1);
  E *b = bin0('+', l, NULL);
  if (!b)
// expected-error@+1 {{'l' is used after it was moved to 'bin0' [weavec-safe:owner-moved]}}
    return l->op;
  e_free(b);
  return 0;
}
int d6(void) {
  E *l = lit(1);
  E *b = bin0('+', l, NULL);
  if (b)
    l->up = b;
  e_free(b);
  return 0;
}
int d7(void) {
  E *l = lit(1);
  E *b = bin0('+', l, NULL);
  if (b)
    l->up = b;
// expected-error@+1 {{'l' is used after it was moved to 'bin0' [weavec-safe:owner-moved]}}
  int v = l->op;
  e_free(b);
  return v;
}
int d8(int c) {
  E *l = lit(1), *b;
  if (c)
    b = bin('!', l, NULL);
  else
    b = bin('-', NULL, l);
  int v = l->op;
  e_free(b);
  return v;
}
int d9(int c) {
  E *l = lit(1), *b;
  if (c) {
    b = bin('!', l, NULL);
  } else {
    e_free(l);
    b = lit(2);
  }
// expected-error@+1 {{'l' is used after it was moved to 'e_free' [weavec-safe:owner-moved]}}
  int v = l->op;
  e_free(b);
  return v;
}
int f1(E *t) {
  E *l = lit(1);
  e_free(t->l);
  t->l = bin('+', l, NULL);
  l->up = t->l;
  return l->op;
}
int f2(E *t) {
  E *l = lit(1);
  e_free(t->l);
  t->l = bin('+', l, NULL);
  e_free(t->l);
  t->l = NULL;
// expected-error@+1 {{'l' points into what 't->l' owned before it was moved to 'e_free' [weavec-safe:stale-borrow]}}
  return l->op;
}
int f3(E **t) {
  E *l = lit(1);
  E *b = bin('+', l, NULL);
  *t = l;
  e_free(b);
  return 0;
}
int f4(void) {
  E *l = lit(1);
// expected-error@+1 {{the result of 'bin' owns a block and is not kept in an owner [weavec-safe:owner-leak]}}
  bin('+', l, NULL);
// expected-error@+1 {{'l' is used after it was moved to 'bin' [weavec-safe:owner-moved]}}
  return l->op;
}
int f5(void) {
  E *l = lit(1);
  E *b = bin('+', l, NULL);
  E *k = l;
  l = lit(2);
  int v = k->op;
  e_free(b);
  e_free(l);
  return v;
}
int f6(void) {
  E *l = lit(1);
  E *b = bin('+', l, NULL);
// expected-error@+1 {{'l' is given up again after it was moved to 'bin' [weavec-safe:owner-moved]}}
  e_free(l);
  e_free(b);
  return 0;
}
int f7(void) {
  E *l = lit(1);
// expected-error@+2 {{'l' is moved to 'bin' (argument 2) and passed to it again (argument 3) [weavec-safe:owner-moved]}}
// expected-error@+1 {{'l' is used after it was moved to 'bin' [weavec-safe:owner-moved]}}
  E *b = bin('+', l, l);
  int v = l->op;
  e_free(b);
  return v;
}
E *WEAVEC_OWNED f8(void) {
  E *l = lit(1);
  E *b = bin('+', l, NULL);
  e_free(b);
// expected-error@+2 {{'l' points into what 'b' owned before it was moved to 'e_free' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'l' is given up again after it was moved to 'bin' [weavec-safe:owner-moved]}}
  return l;
}
E *WEAVEC_OWNED mk(int op, E *WEAVEC_OWNED WEAVEC_ESCAPES l,
                   E *WEAVEC_OWNED WEAVEC_ESCAPES r);
int g1(void) {
  E *l = lit(1), *r = lit(2);
  E *b = mk('+', l, r);
  if (!b)
    return 0;
  l->up = b;
  r->up = b;
  int v = l->op;
  e_free(b);
  return v;
}
int g2(void) {
  E *l = lit(1), *r = lit(2);
  E *b = mk('+', l, r);
// expected-error@+1 {{'l' is used after it was moved to 'mk' [weavec-safe:owner-moved]}}
  l->up = b;
  e_free(b);
  return 0;
}
int g3(void) {
  E *l = lit(1), *r = lit(2);
  E *b = mk('+', l, r);
  if (!b)
    return 0;
  e_free(b);
// expected-error@+1 {{'l' points into what 'b' owned before it was moved to 'e_free' [weavec-safe:stale-borrow]}}
  return l->op;
}
E *WEAVEC_OWNED mk2(int op, E *WEAVEC_OWNED WEAVEC_ESCAPES l) {
  E *e = calloc(1, sizeof *e);
  if (!e) {
    e_free(l);
    return NULL;
  }
  e->op = op;
  e->l = l;
  return e;
}
// expected-error@+1 {{'l' is declared WEAVEC_OWNED WEAVEC_ESCAPES, and is not below what is returned, or another parameter, on every path when 'mk3' returns [weavec-safe:escape]}}
E *WEAVEC_OWNED mk3(int op, E *WEAVEC_OWNED WEAVEC_ESCAPES l) {
  E *e = calloc(1, sizeof *e);
  if (!e)
    abort();
  if (op == 1)
    e_free(l);
  else
    e->l = l;
  return e;
}
E *WEAVEC_OWNED mk4(int op, E *WEAVEC_OWNED WEAVEC_ESCAPES l) {
  return bin(op, l, NULL);
}
// expected-error@+1 {{'l' is declared WEAVEC_OWNED WEAVEC_ESCAPES, and is not below what is returned, or another parameter, on every path when 'mk5' returns [weavec-safe:escape]}}
E *WEAVEC_OWNED mk5(int op, E *WEAVEC_OWNED WEAVEC_ESCAPES l) {
  E *b = bin(op, NULL, NULL);
  e_free(l);
  return b;
}
