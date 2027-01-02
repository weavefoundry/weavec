// RFC 0043 amendment 70: `l->head = n->next;`, which takes `n` out of the
// place that owns it, stops if `l->head` owns another node.
// RUN: %weavec_cc -O2 %s -o %t && %t
// RUN: not --crash %t other 2>&1 | FileCheck %s --check-prefix=OTHER
// RUN: not --crash %t none 2>&1 | FileCheck %s --check-prefix=NONE
// RUN: not --crash %t read 2>&1 | FileCheck %s --check-prefix=READ
// RUN: %weavec_cc -O0 %s -o %t0 && %t0
// RUN: not --crash %t0 other 2>&1 | FileCheck %s --check-prefix=OTHER
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

struct node {
  struct node *WEAVEC_OWNED next;
  struct node *prev;
  int value;
};
struct list {
  struct node *WEAVEC_OWNED head;
  struct node *tail;
};

static void list_remove(struct list *l, struct node *n) {
  if (n->prev)
    n->prev->next = n->next;
  else
    // OTHER: weavec: owner-leak at {{.*}}unlink-owner.c:[[@LINE+2]]:{{[0-9]+}}: 'n' is taken out of 'l->head', which owns another block
    // NONE: weavec: owner-leak at {{.*}}unlink-owner.c:[[@LINE+1]]:{{[0-9]+}}: 'n' is taken out of 'l->head', which owns no block
    l->head = n->next;
  if (n->next)
    n->next->prev = n->prev;
  else
    l->tail = n->prev;
  free(n);
}
static int append(struct list *l, int value) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return -1;
  n->value = value;
  n->prev = l->tail;
  if (l->head)
    l->tail->next = n;
  else
    l->head = n;
  l->tail = n;
  return 0;
}

// The links read first.
static void remove_read(struct list *l, struct node *n) {
  struct node *prev = n->prev, *next = n->next;
  if (prev)
    prev->next = next;
  else
    // READ: weavec: owner-leak at {{.*}}unlink-owner.c:[[#@LINE+1]]:{{[0-9]+}}: 'n' is taken out of 'l->head', which owns no block
    l->head = next;
  if (next)
    next->prev = prev;
  else
    l->tail = prev;
  free(n);
}

static void clear(struct list *WEAVEC_DROPS l) {
  while (l->head)
    list_remove(l, l->head);
}

static int run(struct list *a, struct list *b, char mode) {
  for (int i = 0; i < 4; i++)
    if (append(a, i) != 0)
      return 1;
  if (mode == 'o' && append(b, 9) != 0)
    return 1;
  if (mode == 'r')
    remove_read(b, a->head);
  else if (mode) // the wrong list
    list_remove(b, a->head);
  remove_read(a, a->head->next);
  list_remove(a, a->head);
  list_remove(a, a->tail);
  return a->head != a->tail || a->head->value != 2 ? 2 : 0;
}

int main(int argc, char **argv) {
  struct list a = {0}, b = {0};
  int result = run(&a, &b, argc > 1 ? argv[1][0] : '\0');
  clear(&a);
  clear(&b);
  return result;
}
