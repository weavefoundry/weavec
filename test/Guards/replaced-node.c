// A node that takes the place of another in a list that is linked both ways:
// while a loop walks it, and by a function. The program stops where the place
// that the new node is given does not hold the old one (RFC 0043, amendments
// 336 to 340).
//
// RUN: split-file %s %t
// RUN: %weavec_cc -std=gnu17 -O2 -g -fweavec-safe %t/replace.c -o %t/fast
// RUN: %t/fast | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O0 -g -fweavec-safe %t/replace.c -o %t/plain
// RUN: %t/plain | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -g -fweavec-safe -fweavec-safe-checks=full %t/replace.c -o %t/full
// RUN: env WEAVEC_RT_LEAKS=1 %t/full | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -g -fweavec-safe -fweavec-checks=verify %t/replace.c -o %t/verify
// RUN: env WEAVEC_RT_LEAKS=1 %t/verify | FileCheck %s
// RUN: not --crash %t/fast x 2>&1 | FileCheck --check-prefix=LOST %s
// RUN: not --crash %t/full x 2>&1 | FileCheck --check-prefix=LOST %s
//
// CHECK: 1 2 30 4 30 | 30 4 30 2 1
// CHECK-NEXT: 10 2 300 4 300 | 300 4 300 2 10
// CHECK-NEXT: 2 300 4 | 4 300 2
// LOST: weavec: owner-leak at {{.*}}replace.c:{{[0-9]+}}

//--- replace.c
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  int k;
  struct node *WEAVEC_OWNED next, *prev;
};
struct list {
  struct node *WEAVEC_OWNED first, *last;
};
static struct node *WEAVEC_OWNED node_new(int k) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->k = k;
  return n;
}
static void add(struct list *l, int k) {
  struct node *n = node_new(k);
  n->prev = l->last;
  struct node *at = n;
  if (l->last)
    l->last->next = n;
  else
    l->first = n;
  l->last = at;
}
// `next` in place of `c->next`.
static void rename_all(struct list *l, int from, int to) {
  for (struct node *c = l->first, *next; c; c = next) {
    next = c->next;
    if (c->k == from) {
      struct node *w = node_new(to);
      w->next = next;
      w->prev = c->prev;
      if (c->prev)
        c->prev->next = w;
      else
        l->first = w;
      if (next)
        next->prev = w;
      else
        l->last = w;
      c->next = NULL;
      free(c);
    }
  }
}
static void replace(struct list *l, struct node *old, struct node *WEAVEC_OWNED with) {
  with->next = old->next;
  with->prev = old->prev;
  if (old->prev)
    old->prev->next = with;
  else
    l->first = with;
  if (old->next)
    old->next->prev = with;
  else
    l->last = with;
  old->next = NULL;
  free(old);
}
static void times_ten(struct list *l) {
  for (struct node *c = l->first, *next; c; c = next) {
    next = c->next;
    if (c->k != 2 && c->k != 4)
      replace(l, c, node_new(c->k * 10));
  }
}
static void drop(struct list *l, struct node *n) {
  if (n->prev)
    n->prev->next = n->next;
  else
    l->first = n->next;
  if (n->next)
    n->next->prev = n->prev;
  else
    l->last = n->prev;
  n->next = NULL;
  free(n);
}
static void show(const struct list *l) {
  for (const struct node *n = l->first; n; n = n->next)
    printf("%d ", n->k);
  printf("|");
  for (const struct node *n = l->last; n; n = n->prev)
    printf(" %d", n->k);
  printf("\n");
}
// `c` is not the first one.
static void wrong(struct list *l, struct node *c) {
  struct node *w = node_new(7);
  w->next = c->next;
  l->first = w;
  c->next = NULL;
  free(c);
}
int main(int argc, char **argv) {
  (void)argv;
  struct list l = {NULL, NULL};
  add(&l, 1);
  add(&l, 2);
  add(&l, 3);
  add(&l, 4);
  add(&l, 3);
  rename_all(&l, 3, 30);
  show(&l);
  if (argc > 1)
    wrong(&l, l.last);
  times_ten(&l);
  show(&l);
  drop(&l, l.first);
  drop(&l, l.last);
  show(&l);
  while (l.first)
    drop(&l, l.first);
  return 0;
}
