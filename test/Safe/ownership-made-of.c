// RFC 0043 amendment 241: a node whose block a function of the file stored in
// the one that it returns is a borrow of that.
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
int a1(void) {
  E *l = lit(1), *r = lit(2);
  E *b = bin('+', l, r);
  l->up = b;
  r->up = b;
  int v = l->op;
  e_free(b);
  return v;
}
int a2(void) {
  E *l = lit(1), *r = lit(2);
  E *b = bin0('+', l, r);
  if (!b)
    return 0;
  l->up = b;
  r->up = b;
  int v = l->op;
  e_free(b);
  return v;
}
int a3(void) {
  E *l = lit(1), *r = lit(2);
  E *b = binu('+', l, r);
  e_free(b);
// expected-error@+1 {{'l' points into what 'b' owned before it was moved to 'e_free' [weavec-safe:stale-borrow]}}
  return l->op;
}
int a4(void) {
  E *l = lit(1), *r = lit(2);
  E *b = bin0('+', l, r);
// expected-error@+1 {{'l' is used after it was moved to 'bin0' [weavec-safe:owner-moved]}}
  l->up = b;
  e_free(b);
  return 0;
}
int a5(void) {
  E *l = lit(1);
  E *b = bin('+', l, lit(2));
  e_free(b->l);
  b->l = NULL;
// expected-error@+1 {{'l' points into what 'b->l' owned before it was moved to 'e_free' [weavec-safe:stale-borrow]}}
  int v = l->op;
  e_free(b);
  return v;
}
int a6(void) {
  E *l = lit(1);
  E *b = bin('+', bin('-', l, NULL), lit(2));
  int v = l->op;
  e_free(b);
  return v;
}
E *WEAVEC_OWNED a7(void) {
  E *l = lit(1);
  E *b = bin('+', l, NULL);
  l->up = b;
  return b;
}
void a8(E *t) {
  E *l = lit(1);
  E *b = bin('+', l, NULL);
  e_free(t->l);
  t->l = b;
  l->up = b;
}
int a9(E *t) {
  E *l = lit(1);
  E *b = bin('+', l, NULL);
  e_free(t->l);
  t->l = b;
  e_free(t->l);
  t->l = NULL;
// expected-error@+1 {{'l' points into what 't->l' owned before it was moved to 'e_free' [weavec-safe:stale-borrow]}}
  return l->op;
}
static E *WEAVEC_OWNED not_(E *WEAVEC_OWNED l) { return bin('!', l, NULL); }
int b1(void) {
  E *l = lit(1);
  E *b = not_(l);
  int v = l->op;
  e_free(b);
  return v;
}
E *WEAVEC_OWNED b3(void) {
  E *e = lit(1);
  for (int i = 0; i < 3; i++) {
    E *b = bin('+', e, lit(i));
    e->up = b;
    e = b;
  }
  return e;
}
E *WEAVEC_OWNED xb(int op, E *WEAVEC_OWNED l);
int b4(void) {
  E *l = lit(1);
  E *b = xb('+', l);
// expected-error@+1 {{'l' is used after it was moved to 'xb' [weavec-safe:owner-moved]}}
  int v = l->op;
  e_free(b);
  return v;
}
int b5(void) {
  E *l = lit(1);
  e_free(bin('+', l, NULL));
// expected-error@+1 {{'l' is used after it was moved to 'bin' [weavec-safe:owner-moved]}}
  return l->op;
}
