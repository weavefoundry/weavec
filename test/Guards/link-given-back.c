// RFC 0043, amendment 260: `meld` returns one of the nodes that it was given,
// and says nothing of its `next`: the compiler compares it with null where it
// is assigned.
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O2 -g %s -o %t
// RUN: %t | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t leak 2>&1 | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O0 -g %s -o %t0
// RUN: %t0 | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t0 leak 2>&1 | FileCheck %s

#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  int key;
  struct node *WEAVEC_OWNED child;
  struct node *WEAVEC_OWNED next;
};

static struct node *WEAVEC_OWNED make(int key) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->key = key;
  return n;
}

static struct node *WEAVEC_OWNED meld(struct node *WEAVEC_OWNED a,
                                      struct node *WEAVEC_OWNED b) {
  if (b->key < a->key) {
    struct node *t = a;
    a = b;
    b = t;
  }
  b->next = a->child;
  a->child = b;
  return a;
}

static void node_free(struct node *WEAVEC_OWNED n) {
  while (n) {
    struct node *next = n->next;
    node_free(n->child);
    free(n);
    n = next;
  }
}

int main(int argc, char **argv) {
  (void)argv;
  struct node *a = make(1);
  if (argc > 1)
    a->next = make(9);
  struct node *b = make(2);
  struct node *list = make(3);
  struct node *m = meld(a, b);
  // CHECK: weavec: owner-leak at {{.*}}link-given-back.c:[[@LINE+1]]
  m->next = list;
  for (struct node *n = m; n; n = n->next)
    printf("%d ", n->key);
  // FINE: 1 3 child 2
  printf("child %d\n", m->child->key);
  node_free(m);
  return 0;
}
