// RFC 0043 amendment 323: the trees of a binomial heap are merged while its list
// of roots is walked. Where the local that should have the root before the one
// that goes was never set, roots that the list still has would be lost: the
// program compares, and stops.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: not --crash %t lost 2>&1 | FileCheck %s --check-prefix=LOST
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full | FileCheck %s
// RUN: not --crash %t.full lost 2>&1 | FileCheck %s --check-prefix=LOST
// CHECK: 2:3 2:1 4:7
// CHECK-NEXT: 1:0 4:5
// LOST: weavec: owner-leak at {{.*}}merge-neighbors.c:
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

typedef struct node {
  int key, degree;
  struct node *parent;
  struct node *WEAVEC_OWNED child;
  struct node *WEAVEC_OWNED sibling;
} node;

static node *WEAVEC_OWNED make(int key, int degree,
                               node *WEAVEC_OWNED sibling) {
  node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->key = key;
  n->degree = degree;
  n->sibling = sibling;
  return n;
}

static void drop(node *WEAVEC_OWNED n) {
  while (n) {
    node *next = n->sibling;
    drop(n->child);
    free(n);
    n = next;
  }
}

static void put_below(node *WEAVEC_OWNED child, node *WEAVEC_ESCAPES parent) {
  child->parent = parent;
  child->sibling = parent->child;
  parent->child = child;
  parent->degree++;
}

static node *WEAVEC_OWNED consolidate(node *WEAVEC_OWNED head) {
  node *prev = NULL;
  node *cur = head;
  if (!cur)
    return NULL;
  node *next = cur->sibling;
  while (next) {
    if (cur->degree != next->degree) {
      prev = cur;
      cur = next;
    } else if (cur->key <= next->key) {
      cur->sibling = next->sibling;
      put_below(next, cur);
    } else {
      if (prev)
        prev->sibling = next;
      else
        head = next;
      put_below(cur, next);
      cur = next;
    }
    next = cur->sibling;
  }
  return head;
}

static node *WEAVEC_OWNED careless(node *WEAVEC_OWNED head) {
  node *prev = NULL;
  node *cur = head;
  if (!cur)
    return NULL;
  node *next = cur->sibling;
  while (next) {
    if (cur->degree != next->degree) {
      cur = next;
    } else if (cur->key <= next->key) {
      cur->sibling = next->sibling;
      put_below(next, cur);
    } else {
      if (prev)
        prev->sibling = next;
      else
        head = next;
      put_below(cur, next);
      cur = next;
    }
    next = cur->sibling;
  }
  return head;
}

static void show(const node *n) {
  for (const char *before = ""; n; n = n->sibling, before = " ")
    printf("%s%d:%d", before, n->degree, n->key);
  printf("\n");
}

int main(int argc, char **argv) {
  (void)argv;
  node *roots =
      make(9, 1, make(3, 1, make(4, 1, make(1, 1, make(8, 3, make(7, 3, NULL))))));
  roots = argc == 1 ? consolidate(roots) : careless(roots);
  show(roots);
  drop(roots);
  roots = make(0, 1, make(6, 3, make(5, 3, NULL)));
  roots = argc == 1 ? consolidate(roots) : careless(roots);
  show(roots);
  drop(roots);
  return 0;
}
