// RFC 0068 amendment 10: one file marks and sweeps the objects of a heap, and
// others have errors about pointers to them: the struct that they begin with is
// WEAVEC_ALIASED, which the fixer writes before anything else.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix . -- -std=gnu11 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=HEAP < %t/heap.h
// RUN: cd %t && %weavec check . -- -std=gnu11 | FileCheck %s --check-prefix=CHECK
// FIX: weavec: fix: nothing is left
// HEAP: struct WEAVEC_ALIASED object {
// HEAP-NEXT: int kind, marked;
// HEAP-NEXT: struct object *WEAVEC_OWNED next;
// HEAP: struct pair {
// HEAP: struct object *first, *second;
// CHECK: weavec: no errors
//--- heap.h
#ifndef HEAP_H
#define HEAP_H
struct object {
  int kind, marked;
  struct object *next;
};
struct pair {
  struct object head;
  struct object *first, *second;
};
struct number {
  struct object head;
  double value;
};
struct heap {
  struct object *all;
  struct object *roots[16];
  int depth;
};
struct object *number_new(struct heap *h, double value);
struct object *pair_new(struct heap *h, struct object *first,
                        struct object *second);
void collect(struct heap *h);
void heap_free(struct heap *h);
#endif
//--- heap.c
#include "heap.h"
#include <stdlib.h>
static void mark(struct object *o) {
  if (o == NULL || o->marked)
    return;
  o->marked = 1;
  if (o->kind == 1) {
    struct pair *p = (struct pair *)o;
    mark(p->first);
    mark(p->second);
  }
}
static void sweep(struct heap *h) {
  struct object **at = &h->all;
  while (*at != NULL) {
    struct object *o = *at;
    if (o->marked) {
      o->marked = 0;
      at = &o->next;
    } else {
      *at = o->next;
      free(o);
    }
  }
}
void collect(struct heap *h) {
  for (int i = 0; i < h->depth; ++i)
    mark(h->roots[i]);
  sweep(h);
}
void heap_free(struct heap *h) {
  while (h->all != NULL) {
    struct object *next = h->all->next;
    free(h->all);
    h->all = next;
  }
}
struct object *number_new(struct heap *h, double value) {
  struct number *n = calloc(1, sizeof(*n));
  if (n == NULL)
    abort();
  n->value = value;
  n->head.next = h->all;
  h->all = &n->head;
  return &n->head;
}
struct object *pair_new(struct heap *h, struct object *first,
                        struct object *second) {
  struct pair *p = calloc(1, sizeof(*p));
  if (p == NULL)
    abort();
  p->head.kind = 1;
  p->first = first;
  p->second = second;
  p->head.next = h->all;
  h->all = &p->head;
  return &p->head;
}
//--- main.c
#include "heap.h"
#include <stdio.h>
int main(void) {
  struct heap h = {0};
  struct object *one = number_new(&h, 1);
  struct object *two = number_new(&h, 2);
  struct object *both = pair_new(&h, one, two);
  h.roots[h.depth++] = both;
  collect(&h);
  struct pair *p = (struct pair *)both;
  printf("%g\n", ((struct number *)p->first)->value);
  h.depth = 0;
  collect(&h);
  heap_free(&h);
  return 0;
}
