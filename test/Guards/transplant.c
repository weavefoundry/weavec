// RFC 0043, amendment 275: a subtree takes the place of a node, by the node's
// pointer to its parent. The compiler compares the place with the node when
// the program runs.
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O2 -g %s -o %t
// RUN: %t | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t helper 2>&1 | FileCheck %s --check-prefix=HELPER
// RUN: not --crash %t inline 1 2>&1 | FileCheck %s --check-prefix=INLINE
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O0 -g %s -o %t0
// RUN: %t0 | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t0 helper 2>&1 | FileCheck %s --check-prefix=HELPER
// RUN: not --crash %t0 inline 1 2>&1 | FileCheck %s --check-prefix=INLINE
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -fweavec-checks=verify -O2 -g %s -o %tv
// RUN: %tv | FileCheck %s --check-prefix=FINE

#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  int key;
  struct node *WEAVEC_OWNED left, *WEAVEC_OWNED right;
  struct node *parent;
};
struct tree {
  struct node *WEAVEC_OWNED root;
};

static void transplant(struct tree *t, struct node *u,
                       struct node *WEAVEC_OWNED v) {
  if (!u->parent)
    t->root = v;
  else if (u == u->parent->left)
    u->parent->left = v;
  else
    // HELPER: weavec: owner-leak at {{.*}}transplant.c:[[@LINE+1]]{{(:[0-9]+)?}}: 'u' is taken out of 'u->parent->right', which owns another block
    u->parent->right = v;
  if (v)
    v->parent = u->parent;
}

static struct node *minimum(struct node *n) {
  while (n->left)
    n = n->left;
  return n;
}

static struct node *find(const struct tree *t, int key) {
  struct node *n = t->root;
  while (n && n->key != key)
    n = key < n->key ? n->left : n->right;
  return n;
}

static void insert(struct tree *t, int key) {
  struct node *parent = NULL, *at = t->root;
  while (at) {
    parent = at;
    if (at->key == key)
      return;
    at = key < at->key ? at->left : at->right;
  }
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->key = key;
  n->parent = parent;
  if (!parent)
    t->root = n;
  else if (key < parent->key)
    parent->left = n;
  else
    parent->right = n;
}

static void erase(struct tree *t, struct node *z) {
  if (!z->left) {
    transplant(t, z, z->right);
  } else if (!z->right) {
    transplant(t, z, z->left);
  } else if (z->key % 2) {
    // `y` has a child before it leaves its place.
    struct node *y = minimum(z->right);
    y->left = z->left;
    y->left->parent = y;
    transplant(t, y, y->right);
    y->right = z->right;
    if (y->right)
      y->right->parent = y;
    transplant(t, z, y);
  } else {
    struct node *y = minimum(z->right);
    transplant(t, y, y->right);
    y->left = z->left;
    y->left->parent = y;
    y->right = z->right;
    if (y->right)
      y->right->parent = y;
    transplant(t, z, y);
  }
  free(z);
}

// The same with nothing to call, for a node with one child at most.
static void cut(struct tree *t, struct node *z) {
  if (z->left && z->right)
    return;
  struct node *c = z->left;
  if (!c)
    c = z->right;
  if (!z->parent)
    // INLINE: weavec: owner-leak at {{.*}}transplant.c:[[@LINE+1]]{{(:[0-9]+)?}}: 'z' is taken out of 't->root', which owns another block
    t->root = c;
  else if (z->parent->left == z)
    z->parent->left = c;
  else
    z->parent->right = c;
  if (c)
    c->parent = z->parent;
  free(z);
}

static int check(const struct node *n, const struct node *parent, int low) {
  if (!n)
    return 0;
  if (n->parent != parent || n->key <= low)
    abort();
  return 1 + check(n->left, n, low) + check(n->right, n, n->key);
}

static void clear(struct node *WEAVEC_OWNED n) {
  if (!n)
    return;
  clear(n->left);
  clear(n->right);
  free(n);
}

int main(int argc, char **argv) {
  struct tree t = {0};
  unsigned seed = 7;
  for (int i = 0; i < 300; ++i) {
    seed = seed * 1103515245U + 12345U;
    insert(&t, (int)(seed >> 16U) % 500);
  }
  printf("%d\n", check(t.root, NULL, -1));
  if (argc > 1) {
    // Its pointer to the parent is not where it is.
    struct node *z = minimum(t.root);
    z->parent = argc > 2 ? NULL : t.root;
    if (argc > 2)
      cut(&t, z);
    else
      erase(&t, z);
  }
  for (int i = 0; i < 2000; ++i) {
    seed = seed * 1103515245U + 12345U;
    const int key = (int)(seed >> 16U) % 500;
    struct node *z = find(&t, key);
    if (!z)
      insert(&t, key);
    else if (i % 3 == 0)
      cut(&t, z);
    else
      erase(&t, z);
    check(t.root, NULL, -1);
  }
  printf("%d left\n", check(t.root, NULL, -1));
  clear(t.root);
  return 0;
}
// FINE: {{^[0-9]+$}}
// FINE-NEXT: {{^[0-9]+}} left
