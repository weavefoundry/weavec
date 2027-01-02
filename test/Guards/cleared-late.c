// RFC 0041 amendment 52: the comparison that says which link gave its block away
// stands after what the block was given to. The program does it there, and stops
// where the other link is cleared.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -Werror %s -o %t && %t | FileCheck %s
// RUN: not --crash %t x 2>&1 | FileCheck %s --check-prefix=WRONG1
// RUN: not --crash %t x x 2>&1 | FileCheck %s --check-prefix=WRONG2
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe -Werror %s -o %t && %t | FileCheck %s
// RUN: not --crash %t x 2>&1 | FileCheck %s --check-prefix=WRONG1
// RUN: not --crash %t x x 2>&1 | FileCheck %s --check-prefix=WRONG2
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe-checks=full -fweavec-safe -Werror %s -o %t && %t | FileCheck %s
// RUN: not --crash %t x 2>&1 | FileCheck %s --check-prefix=WRONG1
// RUN: not --crash %t x x 2>&1 | FileCheck %s --check-prefix=WRONG2

#include <stdbool.h>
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
static void node_free(struct node *WEAVEC_OWNED n) {
  if (!n)
    return;
  node_free(n->first);
  node_free(n->second);
  free(n);
}
static struct node *picked(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  if (parent->first == keep)
    parent->first = NULL;
  else
    parent->second = NULL;
  node_free(parent);
  return keep;
}
static struct node *by_the_closed(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  if (parent->first == n)
    parent->second = NULL;
  else
    parent->first = NULL;
  node_free(parent);
  return keep;
}
static struct node *in_arms(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep;
  if (parent->first == n)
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
  if (keep == parent->second)
    parent->second = NULL;
  else
    parent->first = NULL;
  node_free(parent);
  return keep;
}
// The wrong links.
static struct node *wrong(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  if (parent->first != keep)
    parent->first = NULL;
  else
    parent->second = NULL;
  node_free(parent);
  return keep;
}
static struct node *wrong_arms(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep;
  if (parent->first == n)
    keep = parent->second;
  else
    keep = parent->first;
  if (keep == parent->second)
    parent->first = NULL;
  else
    parent->second = NULL;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(parent);
  return keep;
}
static struct node *WEAVEC_OWNED make(int key) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->key = key;
  return n;
}
static struct node *WEAVEC_OWNED join(struct node *WEAVEC_OWNED a,
                                      struct node *WEAVEC_OWNED b) {
  struct node *p = make(0);
  a->parent = p;
  b->parent = p;
  p->first = a;
  p->second = b;
  return p;
}
static int sum(const struct node *n) {
  return n ? n->key * 1 + 10 * sum(n->first) + 7 * sum(n->second) : 0;
}

static struct node *run(int which, struct window *w, struct node *n) {
  switch (which) {
  case 0:
    return picked(w, n);
  case 1:
    return by_the_closed(w, n);
  case 2:
    return in_arms(w, n);
  case 3:
    return wrong(w, n);
  default:
    return wrong_arms(w, n);
  }
}
static void all(int which) {
  for (int i = 0; i < 4; ++i) {
    struct window *w = calloc(1, sizeof *w);
    if (!w)
      abort();
    w->root = join(join(make(1), make(2)), join(make(3), make(4)));
    struct node *in = i < 2 ? w->root->first : w->root->second;
    struct node *kept = run(which, w, i % 2 ? in->first : in->second);
    printf("%d %d;", sum(w->root), kept->key);
    struct node *first = w->root->first;
    kept = run(which, w, first);
    printf("%d %d;", sum(w->root), kept->key);
    node_free(w->root);
    w->root = NULL;
    free(w);
  }
  puts("");
}
int main(int argc, char **argv) {
  (void)argv;
  if (argc > 1) {
    all(argc + 1);
    puts("went on");
  }
  for (int which = 0; which < 3; ++which)
    all(which);
  return 0;
}

// CHECK-COUNT-3: 416 1;58 0;426 2;58 0;261 3;3 3;268 4;4 4;
// WRONG1: owner-leak at {{.*}}: 'keep' is taken out of 'parent->{{(first|second)}}', which owns another block
// WRONG1-NOT: went on
// WRONG2: owner-leak at {{.*}}: 'keep' is taken out of 'parent->{{(first|second)}}', which owns another block
// WRONG2-NOT: went on
