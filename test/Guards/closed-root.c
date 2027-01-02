// RFC 0043 amendment 350: a node with no parent is the root, so the place that
// is set to null beside its release was its own. The program stops where it was
// another window's.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -Werror %s -o %t && %t | FileCheck %s
// RUN: not --crash %t x 2>&1 | FileCheck %s --check-prefix=WRONG1
// RUN: not --crash %t x x 2>&1 | FileCheck %s --check-prefix=WRONG2
// RUN: not --crash %t x x x 2>&1 | FileCheck %s --check-prefix=WRONG3
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe -Werror %s -o %t && %t | FileCheck %s
// RUN: not --crash %t x 2>&1 | FileCheck %s --check-prefix=WRONG1
// RUN: not --crash %t x x 2>&1 | FileCheck %s --check-prefix=WRONG2
// RUN: not --crash %t x x x 2>&1 | FileCheck %s --check-prefix=WRONG3
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe-checks=full -fweavec-safe -Werror %s -o %t && %t | FileCheck %s
// RUN: not --crash %t x 2>&1 | FileCheck %s --check-prefix=WRONG1
// RUN: not --crash %t x x 2>&1 | FileCheck %s --check-prefix=WRONG2
// RUN: not --crash %t x x x 2>&1 | FileCheck %s --check-prefix=WRONG3

#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct node {
  int key;
  struct node *parent;
  struct node *WEAVEC_OWNED first, *WEAVEC_OWNED second;
};
struct window {
  struct node *WEAVEC_OWNED root;
  struct node *focus;
};
static struct node *WEAVEC_OWNED make(int key) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->key = key;
  return n;
}
static void node_free(struct node *WEAVEC_OWNED n) {
  if (!n)
    return;
  node_free(n->first);
  node_free(n->second);
  free(n);
}
static void before(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    w->focus = w->root = NULL;
    node_free(n);
    return;
  }
}
static void after(struct window *w, struct node *n) {
  if (n->parent == NULL) {
    node_free(n);
    w->focus = NULL;
    w->root = NULL;
  }
}
static void rest(struct window *w, struct node *n) {
  if (n->parent) {
    puts("has a parent");
    return;
  }
  w->root = NULL;
  node_free(n);
}
static void set(struct window *w, int key) {
  node_free(w->root);
  w->root = w->focus = make(key);
}
int main(int argc, char **argv) {
  struct window w = {0};
  set(&w, 1);
  before(&w, w.focus);
  printf("%d\n", w.root == NULL);
  set(&w, 2);
  after(&w, w.focus);
  printf("%d\n", w.root == NULL);
  set(&w, 3);
  rest(&w, w.focus);
  printf("%d\n", w.root == NULL);
  if (argc > 1) {
    struct window other = {0};
    set(&w, 4);
    set(&other, 5);
    if (argc == 2)
      before(&other, w.focus);
    else if (argc == 3)
      after(&other, w.focus);
    else
      rest(&other, w.focus);
    puts("went on");
    node_free(other.root);
  }
  node_free(w.root);
  return 0;
}

// CHECK: 1
// CHECK-NEXT: 1
// CHECK-NEXT: 1
// WRONG1: owner-leak at {{.*}}: 'n' is taken out of 'w->root', which owns another block
// WRONG1-NOT: went on
// WRONG2: owner-leak at {{.*}}: 'n' is taken out of 'w->root', which owns another block
// WRONG2-NOT: went on
// WRONG3: owner-leak at {{.*}}: 'n' is taken out of 'w->root', which owns another block
// WRONG3-NOT: went on
