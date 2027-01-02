// RFC 0043, amendment 334: a node is deleted from a tree with pointers to the
// parents through a pointer to the link that it is in; a link that is another
// node's, and a child that is lost, stop the program.
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O0 -g %s -o %t0
// RUN: %t0 | FileCheck %s
// RUN: not --crash %t0 1 2>&1 | FileCheck %s --check-prefix=ASTRAY
// RUN: not --crash %t0 1 2 2>&1 | FileCheck %s --check-prefix=LOST
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O2 -g %s -o %t2
// RUN: %t2 | FileCheck %s
// RUN: not --crash %t2 1 2>&1 | FileCheck %s --check-prefix=ASTRAY
// RUN: not --crash %t2 1 2 2>&1 | FileCheck %s --check-prefix=LOST
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -fweavec-safe-checks=full -O2 -g %s -o %tf
// RUN: %tf | FileCheck %s
// CHECK: {{^}}same{{$}}
// ASTRAY: weavec: owner-leak at {{.*}}: 'n' is taken out of '*at', which owns another block
// LOST: weavec: owner-leak at {{.*}}: 'n' is released while 'n->right' owns a block
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  int key;
  struct node *WEAVEC_OWNED left, *WEAVEC_OWNED right, *up;
};
struct tree {
  struct node *WEAVEC_OWNED root;
};

static void add(struct tree *t, int key) {
  struct node **at = &t->root, *up = NULL;
  while (*at) {
    up = *at;
    at = key < up->key ? &up->left : &up->right;
  }
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->key = key;
  n->up = up;
  *at = n;
}

static struct node *find(const struct tree *t, int key) {
  struct node *n = t->root;
  while (n && n->key != key)
    n = key < n->key ? n->left : n->right;
  return n;
}

// Through a pointer to the link that the node is in.
static void drop(struct tree *t, struct node *n) {
  struct node **at = !n->up             ? &t->root
                     : n->up->left == n ? &n->up->left
                                        : &n->up->right;
  if (n->left && n->right) {
    struct node *low = n->right;
    while (low->left)
      low = low->left;
    if (low->up != n) {
      low->up->left = low->right;
      if (low->right)
        low->right->up = low->up;
      low->right = n->right;
      low->right->up = low;
    }
    low->left = n->left;
    low->left->up = low;
    low->up = n->up;
    *at = low;
  } else {
    struct node *child = n->left ? n->left : n->right;
    if (child)
      child->up = n->up;
    *at = child;
  }
  free(n);
}

// It may have both children.
static void careless(struct tree *t, struct node *n) {
  struct node **at = !n->up             ? &t->root
                     : n->up->left == n ? &n->up->left
                                        : &n->up->right;
  struct node *child = n->left ? n->left : n->right;
  if (child)
    child->up = n->up;
  *at = child;
  free(n);
}

static int check(const struct node *n, const struct node *up, int *last) {
  if (!n)
    return 0;
  assert(n->up == up);
  int count = check(n->left, n, last);
  assert(*last < n->key);
  *last = n->key;
  return count + 1 + check(n->right, n, last);
}

int main(int argc, char **argv) {
  (void)argv;
  struct tree t = {0};
  unsigned random = 7;
  int count = 0;
  for (int i = 0; i < 3000; i++) {
    random = random * 1103515245u + 12345u;
    const int key = (int)(random >> 16) % 60;
    struct node *n = find(&t, key);
    if (n) {
      drop(&t, n);
      count--;
    } else {
      add(&t, key);
      count++;
    }
    int last = -1;
    assert(check(t.root, NULL, &last) == count);
  }
  if (argc == 2) {
    // A parent that is the wrong one.
    while (!(t.root->left && t.root->right && t.root->right->left))
      add(&t, (int)(random++ % 200));
    t.root->right->left->up = t.root;
    drop(&t, t.root->right->left);
  } else if (argc == 3) {
    while (!(t.root->left && t.root->right))
      add(&t, (int)(random++ % 200));
    careless(&t, t.root);
  }
  while (t.root)
    drop(&t, t.root);
  puts("same");
  return 0;
}
