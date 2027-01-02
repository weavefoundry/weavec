// RFC 0062, amendment 6: a function that is given a part of an object, and
// goes from there to the whole (`container_of`, or a struct that begins with
// the part), changes what its caller cannot know of. What it releases there is
// not reused while the caller's pointers may lead to it.
// RUN: split-file %s %t
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -I %t %t/table.c %t/main.c -o %t/two
// RUN: %t/two | FileCheck %t/main.c
// RUN: cat %t/table.c %t/main.c > %t/one.c
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -I %t %t/one.c -o %t/one
// RUN: %t/one | FileCheck %t/main.c

//--- table.h
#ifndef TABLE_H
#define TABLE_H
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
#define container_of(p, T, m) ((T *)((char *)(p) - offsetof(T, m)))
struct sym { int id; };
struct table { int count; };
struct heap { struct sym *WEAVEC_OWNED all; struct table table; };
struct sym *WEAVEC_OWNED sym_new(int id);
void table_clear(struct table *t);
struct part { struct table table; struct sym *WEAVEC_OWNED s; };
void part_clear(struct table *t);
#endif

//--- table.c
#include "table.h"
struct sym *WEAVEC_OWNED sym_new(int id) { struct sym *s = malloc(sizeof *s); if (!s) abort(); s->id = id; return s; }
void table_clear(struct table *t) {
  struct heap *h = container_of(t, struct heap, table);
  free(h->all);
  h->all = NULL;
}
void part_clear(struct table *t) {
  struct part *p = (struct part *)t;
  free(p->s);
  p->s = NULL;
}

//--- main.c
#include "table.h"
__attribute__((noinline)) static int f(struct heap *h) {
  struct sym *s = h->all;
  table_clear(&h->table);
  struct sym *o = sym_new(42);
  int r = s ? s->id : -1;
  free(o);
  return r;
}
__attribute__((noinline)) static int g(struct part *h) {
  struct sym *s = h->s;
  part_clear(&h->table);
  struct sym *o = sym_new(42);
  int r = s ? s->id : -1;
  free(o);
  return r;
}
int main(void) {
  struct heap h = {sym_new(7), {0}};
  // CHECK: heap: 0
  printf("heap: %d\n", f(&h));
  free(h.all);
  struct part p = {{0}, sym_new(7)};
  // CHECK: part: 0
  printf("part: %d\n", g(&p));
  free(p.s);
}
