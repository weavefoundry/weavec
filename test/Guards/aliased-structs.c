// RFC 0068, amendment 1: what is read through a stale pointer to an object of a
// WEAVEC_ALIASED struct is its own block, and what was borrowed through one is
// held where another pointer changes it.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t
// RUN: %t 0 | FileCheck --check-prefix=STALE %s
// RUN: not --crash %t 1 2>&1 | FileCheck --check-prefix=GONE %s
// RUN: not --crash %t 2 2>&1 | FileCheck --check-prefix=GONE %s
// RUN: not --crash %t 3 2>&1 | FileCheck --check-prefix=GONE %s
// RUN: not --crash %t 4 2>&1 | FileCheck --check-prefix=GONE %s
// RUN: %t 5 | FileCheck --check-prefix=EMPTY %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: not --crash %t.full 0 2>&1 | FileCheck --check-prefix=GONE %s
// RUN: not --crash %t.full 1 2>&1 | FileCheck --check-prefix=GONE %s
// STALE: stale 0 2
// GONE: weavec: heap-use-after-free at
// EMPTY: name '(null)'
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct WEAVEC_ALIASED obj { int kind; bool marked; char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name; struct obj *WEAVEC_OWNED next; };
struct heap { struct obj *WEAVEC_OWNED objects; };
#define NI __attribute__((noinline))
#define STR *WEAVEC_NULL_TERMINATED
WEAVEC_GUARDED NI char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED mk(const char STR s) { char *p = strdup(s); if (!p) abort(); return p; }
NI struct obj *add(struct heap *h, int kind) {
  struct obj *o = calloc(1, sizeof *o);
  if (!o) abort();
  o->kind = kind;
  o->name = mk(kind == 1 ? "one" : "two");
  o->next = h->objects;
  h->objects = o;
  return o;
}
NI void collect(struct heap *h) {
  while (h->objects) {
    struct obj *o = h->objects;
    h->objects = o->next;
    free(o->name);
    free(o);
  }
}
NI void clear(struct obj *o) { free(o->name); o->name = NULL; }
NI void show(const char *what, const char STR s) { printf("%s '%s'\n", what, s ? s : "(null)"); }
// 0: a stale reference to an object reads its own block.
NI void stale(struct heap *h) {
  struct obj *a = add(h, 1);
  collect(h);
  struct obj *b = add(h, 2);
  printf("stale %d %d\n", a->kind, b->kind);
  collect(h);
}
// 1: the callee borrows a name through one, and changes it through the other.
NI void two(struct obj *a, struct obj *b) {
  const char STR s = a->name;
  clear(b);
  char *t = mk("abc");
  show("two", s);
  free(t);
}
// 2: a name, and the heap collected beside it.
NI void beside(struct heap *h, struct obj *a) {
  const char STR s = a->name;
  collect(h);
  char *t = mk("xyz");
  show("beside", s);
  free(t);
  printf("beside %d\n", a->kind);
}
// 3: directly.
NI void direct(struct obj *a, struct obj *b) {
  const char STR s = a->name;
  free(b->name);
  b->name = NULL;
  char *t = mk("abc");
  show("direct", s);
  free(t);
}
// 4: a name given with the heap.
NI void named(struct heap *h, struct obj *a, const char STR s) {
  collect(h);
  char *t = mk("xyz");
  show("named", s);
  free(t);
  (void)a;
}
// 5: a name that the other pointer released.
NI void other(struct obj *a, struct obj *b) {
  clear(a);
  show("name", b->name);
}
int main(int argc, char **argv) {
  struct heap h = {0};
  const int n = argc > 1 ? atoi(argv[1]) : 0;
  struct obj *a = add(&h, 1);
  switch (n) {
  case 0:
    collect(&h);
    stale(&h);
    break;
  case 1:
    two(a, a);
    break;
  case 2:
    beside(&h, a);
    break;
  case 3:
    direct(a, a);
    break;
  case 4:
    named(&h, a, a->name);
    break;
  default:
    other(a, a);
    break;
  }
  collect(&h);
  return 0;
}
