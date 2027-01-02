// RFC 0043, amendment 264: `n->next = at; at->prev->next = n;`: the compiler
// compares the place that `n` goes to with `at` when the program runs.
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O2 -g %s -o %t
// RUN: %t | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t other 2>&1 | FileCheck %s --check-prefix=OTHER
// RUN: not --crash %t head 1 2>&1 | FileCheck %s --check-prefix=HEAD
// RUN: not --crash %t rest 1 2 2>&1 | FileCheck %s --check-prefix=REST
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O0 -g %s -o %t0
// RUN: %t0 | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t0 other 2>&1 | FileCheck %s --check-prefix=OTHER
// RUN: not --crash %t0 head 1 2>&1 | FileCheck %s --check-prefix=HEAD
// RUN: not --crash %t0 rest 1 2 2>&1 | FileCheck %s --check-prefix=REST

#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  int key;
  struct node *WEAVEC_OWNED next;
  struct node *prev;
};
struct list {
  struct node *WEAVEC_OWNED head;
};

static struct node *WEAVEC_OWNED make(int key) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->key = key;
  return n;
}

// `at` goes behind `n`, which goes where `where` is.
static void put(struct list *l, struct node *WEAVEC_ESCAPES at,
                struct node *WEAVEC_ESCAPES where,
                struct node *WEAVEC_OWNED n) {
  n->next = at;
  n->prev = where->prev;
  if (where->prev)
    // OTHER: weavec: owner-leak at {{.*}}insert-before.c:[[@LINE+1]]{{(:[0-9]+)?}}: 'at' is taken out of 'where->prev->next', which owns another block
    where->prev->next = n;
  else
    // HEAD: weavec: owner-leak at {{.*}}insert-before.c:[[@LINE+1]]{{(:[0-9]+)?}}: 'at' is taken out of 'l->head', which owns another block
    l->head = n;
  at->prev = n;
}

// `rest` is a list of its own: the place that `n` goes to has to be empty.
static void append(struct list *l, struct node *WEAVEC_OWNED rest,
                   struct node *WEAVEC_OWNED n) {
  n->next = rest;
  rest->prev = n;
  if (n->prev)
    n->prev->next = n;
  else
    // REST: weavec: owner-leak at {{.*}}insert-before.c:[[@LINE+1]]{{(:[0-9]+)?}}: 'l->head' is assigned over while it owns a block
    l->head = n;
}

static void clear(struct list *WEAVEC_DROPS l) {
  struct node *n = l->head;
  while (n) {
    struct node *next = n->next;
    free(n);
    n = next;
  }
  l->head = NULL;
}

int main(int argc, char **argv) {
  (void)argv;
  struct list l = {0};
  append(&l, make(4), make(1));
  put(&l, l.head, l.head, make(0));
  put(&l, l.head->next->next, l.head->next->next, make(3));
  for (int i = 0; i < 2; ++i)
    put(&l, l.head->next->next, l.head->next->next, make(2));
  // FINE: 0 1 2 2 3 4
  for (struct node *n = l.head; n; n = n->next)
    printf("%d ", n->key);
  puts("");
  fflush(stdout);
  if (argc == 2)
    put(&l, l.head, l.head->next, make(9));
  if (argc == 3)
    put(&l, l.head->next, l.head, make(9));
  if (argc == 4)
    append(&l, make(8), make(9));
  clear(&l);
}
