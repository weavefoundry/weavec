// RFC 0043 amendment 261: where in the object the other argument points, as
// far as the caller knows it, and through a local that walks (y->a).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct item {
  int v;
  char *WEAVEC_OWNED name;
  struct item *WEAVEC_OWNED next;
} item;
typedef struct box {
  item *WEAVEC_OWNED a;
  item *WEAVEC_OWNED b;
  struct {
    item *WEAVEC_OWNED c;
    int n;
  } in;
  struct box *WEAVEC_OWNED sub;
} box;
static int f1(box *x, item *i) {
  const char *p = x->b->name;
  free(i->name);
  i->name = NULL;
  return p[0];
}
static int f2(box *x, item *i) {
  const char *p = x->a->name;
  free(i->name);
  i->name = NULL;
  return p[0];
}
static int f3(box *x, item *i) {
  item *q = x->a;
  while (q->next)
    q = q->next;
  free(i->name);
  i->name = NULL;
  return q->name[0];
}
static int f4(box *x, item *i) {
  const char *p = x->sub->a->name;
  free(i->name);
  i->name = NULL;
  return p[0];
}
static item *last(item *i) {
  while (i && i->next)
    i = i->next;
  return i;
}
void a1(box *x) {
  item *i = x->a;
  f1(x, i);
}
void a2(box *x) {
  item *i = x->b;
// expected-error@+1 {{'x' and 'i' overlap, and 'f1' may change owners through argument 2 [weavec-safe:call-alias]}}
  f1(x, i);
}
void a3(box *x) {
  item *i = last(x->a);
  f1(x, i);
}
void a4(box *x) {
  item *i = last(x->b);
// expected-error@+1 {{'x' and 'i' overlap, and 'f1' may change owners through argument 2 [weavec-safe:call-alias]}}
  f1(x, i);
}
void a5(box *x) {
  for (item *i = x->a; i; i = i->next)
    f1(x, i);
}
void a6(box *x) {
  for (item *i = x->b; i; i = i->next)
// expected-error@+1 {{'x' and 'i' overlap, and 'f1' may change owners through argument 2 [weavec-safe:call-alias]}}
    f1(x, i);
}
void a7(box *x, int c) {
  item *i = c ? x->a : x->b;
// expected-error@+1 {{'x' and 'i' overlap, and 'f1' may change owners through argument 2 [weavec-safe:call-alias]}}
  f1(x, i);
}
void a8(box *x, int c) {
  item *i = c ? x->a : x->in.c;
  f1(x, i);
}
void a9(box *x) { f1(x, x->a); }
// expected-error@+1 {{'x' and 'x->b' overlap, and 'f1' may change owners through argument 2 [weavec-safe:call-alias]}}
void b1(box *x) { f1(x, x->b); }
void b2(box *x) { f1(x, x->in.c); }
void b3(box *x) { f1(x, x->a->next); }
void b4(box *x) { f1(x, x->b->next); }
void c1(box *x) { f2(x, x->b); }
// expected-error@+1 {{'x' and 'x->a' overlap, and 'f2' may change owners through argument 2 [weavec-safe:call-alias]}}
void c2(box *x) { f2(x, x->a); }
void c3(box *x) { f2(x, x->sub->a); }
// expected-error@+1 {{'x->sub' and 'x->sub->a' overlap, and 'f2' may change owners through argument 2 [weavec-safe:call-alias]}}
void c4(box *x) { f2(x->sub, x->sub->a); }
void c5(box *x) { f2(x->sub, x->a); }
void c6(box *x) {
  box *y = x->sub;
// expected-error@+1 {{'y' and 'y->a' overlap, and 'f2' may change owners through argument 2 [weavec-safe:call-alias]}}
  f2(y, y->a);
}
void c7(box *x) {
  box *y = x->sub;
  f2(y, y->b);
}
void c8(box *x) {
  box *y = x->sub;
  item *i = y->a;
// expected-error@+1 {{'y' and 'i' overlap, and 'f2' may change owners through argument 2 [weavec-safe:call-alias]}}
  f2(y, i);
}
void c9(box *x) {
  box *y = x->sub;
  item *i = y->b;
  f2(y, i);
}
void d1(box *x) { f3(x, x->a); }
void d2(box *x) { f3(x, x->b); }
void e1(box *x) { f4(x, x->a); }
// expected-error@+1 {{'x' and 'x->sub->a' overlap, and 'f4' may change owners through argument 2 [weavec-safe:call-alias]}}
void e2(box *x) { f4(x, x->sub->a); }
void e3(box *x) { f4(x, x->sub->b); }
void e4(box *x) {
  for (box *y = x; y; y = y->sub)
// expected-error@+1 {{'x' and 'y->a' overlap, and 'f4' may change owners through argument 2 [weavec-safe:call-alias]}}
    f4(x, y->a);
}
void e5(box *x) {
  for (box *y = x; y; y = y->sub)
    if (y->a)
// expected-error@+1 {{'x' and 'y->b' overlap, and 'f4' may change owners through argument 2 [weavec-safe:call-alias]}}
      f4(x, y->b);
}
void e7(void) {
  box z = {0};
// expected-error@+1 {{'&z' and 'z.a' overlap, and 'f2' may change owners through argument 2 [weavec-safe:call-alias]}}
  f2(&z, z.a);
  f2(&z, z.b);
}
void e8(void) {
  box z = {0};
  f2(&z, z.b);
}
void w1(box *x) {
  item *i = x->a;
  i = i->next;
  f1(x, i);
}
void w2(box *x) {
  item *i = x->a;
  if (x->in.n)
    i = i->next;
  f1(x, i);
}
void w3(box *x) {
  item *i = x->a;
  while (x->in.n)
    i = i->next;
  f1(x, i);
}
void w4(box *x) {
  for (item *i = x->a; i; i = i->next)
    f1(x, i);
}
void w5(box *x) {
  item *i = x->a;
  while (i) {
    f1(x, i);
    i = i->next;
  }
}
void w6(box *x) {
  item *i = x->a;
  while (i) {
    f1(x, i);
    break;
  }
}

static int g(box *x, item *i) {
  item *q = x->a;
  free(i->name);
  i->name = NULL;
  x->a = q->next;
  q->next = NULL;
  free(q->name);
  free(q);
  return i->v;
}
void y4(box *x) {
  for (box *y = x; y; y = y->sub)
// expected-error@+1 {{'x' and 'y->a' overlap, and 'f4' may change owners through argument 2 [weavec-safe:call-alias]}}
    f4(x, y->a);
}
void y5(box *x) {
  box *y = x->sub;
// expected-error@+1 {{'x' and 'y->a' overlap, and 'f4' may change owners through argument 2 [weavec-safe:call-alias]}}
  f4(x, y->a);
}
void y6(box *x, int n) {
  box *y = x;
  while (y->b->v != n)
    y = y->sub;
// expected-error@+1 {{'y->a' and 'x' overlap, and 'g' may change owners through argument 1 [weavec-safe:call-alias]}}
  g(x, y->a);
}
void y7(box *x, int n) {
  box *y = x->sub;
  while (y->b->v != n)
    y = y->sub;
  item *i = y->a;
// expected-error@+1 {{'x' and 'i' overlap, and 'f4' may change owners through argument 2 [weavec-safe:call-alias]}}
  f4(x, i);
}
void y8(box *x, int n) {
  box *y = x->sub;
  while (y->b->v != n)
    y = y->sub;
// expected-error@+1 {{'x' and 'y->a' overlap, and 'f4' may change owners through argument 2 [weavec-safe:call-alias]}}
  f4(x, y->a);
}
void y9(box *x, int n) {
  box *y = x;
// expected-error@+1 {{'y->a' and 'x' overlap, and 'g' may change owners through argument 1 [weavec-safe:call-alias]}}
  g(x, y->a);
}
