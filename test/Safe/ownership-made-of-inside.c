// RFC 0043 amendment 241: what pointed into such a node still does.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct E {
  int op;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
  struct E *WEAVEC_OWNED l, *WEAVEC_OWNED r;
  struct E *up;
} E;
void e_free(E *WEAVEC_OWNED e);
E *WEAVEC_OWNED lit(int v);
static E *WEAVEC_OWNED bin(int op, E *WEAVEC_OWNED l, E *WEAVEC_OWNED r) {
  E *e = calloc(1, sizeof *e);
  if (!e)
    abort();
  e->op = op;
  e->l = l;
  e->r = r;
  return e;
}
static E *WEAVEC_OWNED tri(E *WEAVEC_OWNED c, E *WEAVEC_OWNED l,
                           E *WEAVEC_OWNED r) {
  E *e = bin('?', bin(':', l, r), c);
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
static E *WEAVEC_OWNED steal(E *t, E *WEAVEC_OWNED l) {
  E *e = bin('!', l, NULL);
  e_free(t->l);
  t->l = l->l;
  l->l = NULL;
  return e;
}
static E *WEAVEC_OWNED steal2(E *t, E *WEAVEC_OWNED l) {
  if (t->l)
    abort();
  t->l = l->l;
  l->l = NULL;
  return bin('!', l, NULL);
}
int a1(void) {
  E *l = lit(1);
  const char *n = l->name;
  E *b = bin('+', l, NULL);
  int v = n ? n[0] : 0;
  e_free(b);
  return v;
}
int a2(void) {
  E *l = lit(1);
  const char *n = l->name;
  E *b = bin('+', l, NULL);
  e_free(b);
// expected-error@+1 {{'n' points into what 'b' owned before it was moved to 'e_free' [weavec-safe:stale-borrow]}}
  return n ? n[0] : 0;
}
int a3(void) {
  E *l = lit(1);
  const char *n = l->name;
  E *b = bin('+', l, NULL);
  e_free(b->l);
  b->l = NULL;
// expected-error@+1 {{'n' points into what 'b->l' owned before it was moved to 'e_free' [weavec-safe:stale-borrow]}}
  int v = n ? n[0] : 0;
  e_free(b);
  return v;
}
int a4(int n) {
  E *l = lit(1);
  E *first = l;
  while (n--)
    l = bin('+', l, lit(2));
  int v = first->op;
  e_free(l);
  return v;
}
int a5(int n) {
  E *l = lit(1);
  E *first = l;
  while (n--)
    l = bin('+', l, lit(2));
  e_free(l);
// expected-error@+1 {{'first' points into what 'l' owned before it was moved to 'e_free' [weavec-safe:stale-borrow]}}
  return first->op;
}
int a6(int n) {
  E *l = lit(1);
  E *first = l;
  while (n--) {
    l = bin('+', l, lit(2));
    if (n == 3) {
      e_free(l);
      l = lit(3);
    }
  }
// expected-error@+1 {{'first' points into what 'l' owned before it was moved to 'e_free' [weavec-safe:stale-borrow]}}
  int v = first->op;
  e_free(l);
  return v;
}
int a7(void) {
  E *l = lit(1);
  const char *n = l->name;
  E *b = tri(lit(2), l, NULL);
  int v = n ? n[0] : 0;
  l->up = b;
  e_free(b);
  return v;
}
int a8(void) {
  E *l = lit(1);
  const char *n = l->name;
  E *b = bin0('+', l, NULL);
// expected-error@+1 {{'n' points into what 'l' owned before it was moved to 'bin0' [weavec-safe:stale-borrow]}}
  int v = n ? n[0] : 0;
  e_free(b);
  return v;
}
int a9(E *t) {
  E *l = lit(1);
  E *k = l->l;
  E *b = steal(t, l);
// expected-error@+1 {{'k' points into what 'l' owned before it was moved to 'steal' [weavec-safe:stale-borrow]}}
  int v = k ? k->op : 0;
  e_free(b);
  return v;
}
int b1(E *t) {
  E *l = lit(1);
  E *k = l->l;
  E *b = steal2(t, l);
  e_free(t->l);
  t->l = NULL;
// expected-error@+1 {{'k' points into what 'l' owned before it was moved to 'steal2' [weavec-safe:stale-borrow]}}
  int v = k ? k->op : 0;
  e_free(b);
  return v;
}
int b2(void) {
  E *l = lit(1), *r = lit(2);
  E *k = l->l;
  E *b = bin('+', l, r);
  e_free(b->r);
  b->r = NULL;
  int v = k ? k->op : 0;
  e_free(b);
  return v;
}
int b3(void) {
  E *l = lit(1), *r = lit(2);
  E *b = bin('+', l, r);
  e_free(b->l);
  b->l = b->r;
  b->r = NULL;
  int v = r->op;
  e_free(b);
  return v;
}
int b4(void) {
  E *l = lit(1), *r = lit(2);
  E *b = bin('+', l, r);
  e_free(b->l);
  b->l = b->r;
  b->r = NULL;
// expected-error@+1 {{'l' points into what 'b->l' owned before it was moved to 'e_free' [weavec-safe:stale-borrow]}}
  int v = l->op;
  e_free(b);
  return v;
}
int b5(E **x) {
  E *l = lit(1);
  *x = l;
  E *b = bin('+', l, NULL);
  *x = NULL;
  e_free(b);
  return 0;
}
