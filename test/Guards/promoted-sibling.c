// RFC 0043 amendment 347: a pane is closed, and the other child of its split
// takes the place of the split. Which child the pane is says one comparison;
// that the other link has it if it does not hold is compared when the program
// runs.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t0 && %t0 | FileCheck %s
// RUN: %weavec_cc -O1 -fweavec-safe -fweavec-safe-checks=full %s -o %t1 && %t1 | FileCheck %s
// RUN: not --crash %t wrong 2>&1 | FileCheck %s --check-prefix=WRONG
// RUN: not --crash %t0 wrong 2>&1 | FileCheck %s --check-prefix=WRONG
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  int pane;
  struct node *parent;
  struct node *WEAVEC_OWNED first, *WEAVEC_OWNED second;
};
struct window {
  struct node *WEAVEC_OWNED root;
};

static void node_free(struct node *WEAVEC_OWNED n) {
  if (!n)
    return;
  node_free(n->first);
  node_free(n->second);
  free(n);
}
static struct node *WEAVEC_OWNED leaf(int pane) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->pane = pane;
  return n;
}
static struct node *WEAVEC_OWNED split(struct node *WEAVEC_OWNED first,
                                       struct node *WEAVEC_OWNED second) {
  struct node *n = leaf(0);
  first->parent = n;
  second->parent = n;
  n->first = first;
  n->second = second;
  return n;
}

// `?:`.
static void close_pick(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(n);
  // WRONG: weavec: owner-leak at {{.*}}promoted-sibling.c:[[#@LINE-10]]
  free(parent);
}

// `if`, with the comparison turned around.
static void close_if(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  struct node *keep;
  if (n != parent->second)
    keep = parent->second;
  else
    keep = parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(n);
  free(parent);
}

// A flag.
static void close_flag(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  bool left = parent->first == n;
  struct node *keep = left ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(n);
  free(parent);
}

static void show(const struct node *n) {
  if (n->pane) {
    printf("%d", n->pane);
    return;
  }
  printf("(");
  show(n->first);
  printf(" ");
  show(n->second);
  printf(")");
}
static struct node *lookup(struct node *n, int pane) {
  if (!n || n->pane == pane)
    return n;
  struct node *found = lookup(n->first, pane);
  return found ? found : lookup(n->second, pane);
}

int main(int argc, char **argv) {
  (void)argv;
  for (int how = 0; how < 3; how++) {
    struct window w = {
        split(split(leaf(1), leaf(2)), split(split(leaf(3), leaf(4)), leaf(5)))};
    // CHECK-COUNT-3: ((1 2) ((3 4) 5)) (1 ((3 4) 5)) (1 (4 5)) (1 4) 4
    show(w.root);
    static const int order[] = {2, 3, 5, 1};
    for (int i = 0; i < 4; i++) {
      struct node *n = lookup(w.root, order[i]);
      if (!n)
        abort();
      if (argc > 1 && i == 1)
        // The split of 5, which is not the parent of 3.
        n->parent = n->parent->parent;
      if (how == 0)
        close_pick(&w, n);
      else if (how == 1)
        close_if(&w, n);
      else
        close_flag(&w, n);
      printf(" ");
      show(w.root);
    }
    printf("\n");
    node_free(w.root);
  }
  return 0;
}
