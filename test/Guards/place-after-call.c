// What a call is given is read from a place whose name the call changes: the
// place is not read again after it, unless it has to be emptied (RFC 0062,
// amendment 11).
// RUN: %weavec_cc -O0 -g -fweavec-safe %s -o %t0 && %t0 | FileCheck %s
// RUN: %weavec_cc -O2 -g -fweavec-safe %s -o %t2 && %t2 | FileCheck %s
// RUN: %weavec_cc -O2 -g -fweavec-safe -fweavec-safe-checks=full %s -o %tf && %tf | FileCheck %s
// CHECK: pop dbc
// CHECK-NEXT: pop cbc
// CHECK-NEXT: pop bbc
// CHECK-NEXT: pop abc
// CHECK-NEXT: pop dbc
// CHECK: drop one
// CHECK-NEXT: none text
// CHECK-NEXT: ok
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct it {
  char *WEAVEC_OWNED name;
  int k;
};
struct tb {
  struct it * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) v;
  size_t cap, n;
  struct it *WEAVEC_OWNED one;
};
typedef struct tv {
  enum { NO, STR } t;
  union {
    char *WEAVEC_OWNED WEAVEC_WHEN(STR) s;
    long i;
  } as WEAVEC_TAGGED_BY(t);
} tv;
struct bx {
  tv *WEAVEC_OWNED x;
};
// The call changes what the place of its argument is named by.
static void pop(struct tb *t, const char *name) {
  printf("pop %s\n", name);
  struct it *g = t->v[t->n - 1];
  t->v[--t->n] = NULL;
  free(g->name);
  free(g);
}
static void a(struct tb *t) {
  while (t->n)
    pop(t, t->v[t->n - 1]->name);
}
static void drop1(struct tb *t, const char *name) {
  printf("drop %s\n", name);
  free(t->one->name);
  free(t->one);
  t->one = NULL;
}
static void b(struct tb *t) { drop1(t, t->one->name); }
static void none(struct bx *b, const char *s) {
  printf("none %s\n", s);
  free(b->x->as.s);
  b->x->t = NO;
}
static void c(struct bx *b) {
  if (b->x->t == STR)
    none(b, b->x->as.s);
}
int main(int argc, char **argv) {
  struct tb t = {0};
  t.v = calloc(4, sizeof *t.v);
  if (!t.v)
    return 1;
  t.cap = 4;
  for (int r = 0; r < 2; r++) {
    for (int i = 0; i < 4; i++) {
      struct it *p = calloc(1, sizeof *p);
      if (!p)
        abort();
      p->name = strdup("abc");
      p->name[0] += i;
      t.v[t.n++] = p;
    }
    a(&t);
  }
  t.one = calloc(1, sizeof *t.one);
  t.one->name = strdup("one");
  b(&t);
  struct bx x = {calloc(1, sizeof(tv))};
  x.x->t = STR;
  x.x->as.s = strdup("text");
  c(&x);
  free(x.x);
  free(t.v);
  puts("ok");
}
