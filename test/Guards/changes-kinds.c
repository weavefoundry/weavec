// RFC 0062, amendments 9 and 10: what a function borrows through an aliased
// object, beside a block that is given, and of a struct that is given, reads its
// own block after a change that no rule follows.
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=bounds %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// CHECK: one 0
// CHECK-NEXT: two 0
// CHECK-NEXT: three 0
// CHECK-NEXT: four 0
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
#define OUT __attribute__((noinline))
struct item {
  int id;
  struct item *WEAVEC_OWNED next;
};
struct box {
  struct item *WEAVEC_OWNED head;
  int n;
};
struct WEAVEC_ALIASED owner {
  struct box *WEAVEC_OWNED box;
  struct item *WEAVEC_OWNED spare;
};
struct view {
  struct owner *o;
  struct box *b;
};
OUT static struct item *WEAVEC_OWNED make(int id) {
  struct item *i = calloc(1, sizeof *i);
  if (!i)
    abort();
  i->id = id;
  return i;
}
OUT static void items_free(struct item *WEAVEC_OWNED i) {
  while (i) {
    struct item *n = i->next;
    free(i);
    i = n;
  }
}
OUT static void swap(struct box *b, int id) {
  items_free(b->head);
  b->head = NULL;
  b->head = make(id);
}
OUT static void swap_owner(struct owner *o, int id) {
  if (o->box)
    swap(o->box, id);
}
/* 1: a borrow through an aliased object, held by the function that has it */
OUT static void one(struct owner *o, struct owner *same) {
  const struct item *i = o->box ? o->box->head : NULL;
  swap_owner(same, 7);
  if (i)
    printf("one %d\n", i->id);
}
/* 2: a callee that borrows through an aliased argument */
OUT static void inner(const struct item *i, struct owner *o) {
  swap_owner(o, 8);
  printf("two %d\n", i->id);
}
OUT static void two(struct view v) {
  if (v.b && v.b->head)
    inner(v.b->head, v.o);
}
/* 3: given up beside what leads to it by a reference */
OUT static void keep(struct box *b,
                     struct item *WEAVEC_OWNED WEAVEC_ESCAPES i) {
  items_free(i->next);
  i->next = NULL;
  struct item *old = b->head;
  b->head = NULL;
  i->next = old;
  b->head = i;
}
OUT static void three(struct box *b, struct view v) {
  struct item *n = make(3);
  const struct item *look = n;
  keep(v.b, n);
  swap(b, 9);
  printf("three %d\n", look->id);
}
/* 4: a struct with an owner that is given, beside what refers into it */
struct job {
  struct box *WEAVEC_OWNED box;
  int k;
};
OUT static void done(struct job j, const struct item *i) {
  if (j.box)
    items_free(j.box->head);
  free(j.box);
  struct item *n = make(4);
  printf("four %d\n", i->id);
  free(n);
}
struct ref {
  struct item *i;
};
OUT static void four(struct job j, const struct ref *r) { done(j, r->i); }
int main(void) {
  struct owner *o = calloc(1, sizeof *o);
  struct box *b = calloc(1, sizeof *b);
  if (!o || !b)
    abort();
  b->head = make(1);
  o->box = b;
  one(o, o);
  struct view v = {.o = o, .b = o->box};
  two(v);
  if (o->box)
    three(o->box, v);
  if (o->box && o->box->head) {
    struct ref r = {.i = o->box->head};
    struct job j = {.box = o->box, .k = 1};
    o->box = NULL;
    four(j, &r);
  }
  items_free(o->spare);
  if (o->box)
    items_free(o->box->head);
  free(o->box);
  free(o);
  return 0;
}
