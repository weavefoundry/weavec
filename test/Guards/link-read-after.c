// RFC 0043 amendment 283: what was read from a link after its block was stored
// in the place before it is the node that follows, in every mode; and one that
// is released since, through a path that no rule follows, stops or reads zero.
//
// RUN: %weavec_cc -fweavec-safe -O2 -g %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -fweavec-safe -O0 -g %s -o %t0 && %t0 | FileCheck %s
// RUN: %weavec_cc -fweavec-safe -fweavec-safe-checks=full -O2 -g %s -o %tf
// RUN: %tf | FileCheck %s
// RUN: not --crash %tf late 2>&1 | FileCheck %s --check-prefix=LATE
// CHECK: 1 2 4 5 7 8 | 6
// CHECK-NEXT: next 5
// CHECK-NEXT: 1 2 5 7 8 | 5
// LATE: weavec: heap-use-after-free at
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  int value;
  struct node *previous;
  struct node *WEAVEC_OWNED next;
};
struct list {
  struct node *WEAVEC_OWNED first;
  struct node *last;
  int count;
};

static void append(struct list *l, int value) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->value = value;
  n->previous = l->last;
  if (l->last)
    l->last->next = n;
  else
    l->first = n;
  l->last = n;
  l->count++;
}
static struct node *drop(struct list *l, struct node *n) {
  if (n->previous)
    n->previous->next = n->next;
  else
    l->first = n->next;
  if (n->next)
    n->next->previous = n->previous;
  else
    l->last = n->previous;
  struct node *next = n->next;
  free(n);
  l->count--;
  return next;
}
static void filter(struct list *l, int by) {
  for (struct node *n = l->first; n;)
    n = n->value % by == 0 ? drop(l, n) : n->next;
}
static void show(const struct list *l) {
  for (const struct node *n = l->first; n; n = n->next)
    printf("%d ", n->value);
  printf("| %d\n", l->count);
}
static int late(struct list *l, struct node *n) {
  n->previous->next = n->next;
  struct node *next = n->next;
  free(n);
  while (l->first) {
    struct node *first = l->first;
    l->first = first->next;
    free(first);
  }
  return next ? next->value : 0;
}

int main(int argc, char **argv) {
  (void)argv;
  struct list l = {0};
  for (int i = 1; i <= 8; i++)
    append(&l, i);
  filter(&l, 3);
  show(&l);
  if (argc > 1)
    return late(&l, l.first->next);
  printf("next %d\n", drop(&l, l.first->next->next)->value);
  show(&l);
  while (l.first)
    drop(&l, l.first);
}
