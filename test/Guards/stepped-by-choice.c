// RFC 0043 amendment 308: `at = key < ... ? &(*at)->left : &(*at)->right;`
// gives `at` another place: a local that was read from the old one is taken
// out of `*at` only if the block is there, which the program compares.
// RUN: %weavec_cc -std=gnu17 -O2 -g -fweavec-safe %s -o %t
// RUN: %t 5 | FileCheck %s --check-prefix=FIRST
// RUN: not --crash %t 1 2>&1 | FileCheck %s --check-prefix=OTHER
// RUN: %weavec_cc -std=gnu17 -O0 -g -fweavec-safe %s -o %t0
// RUN: not --crash %t0 1 2>&1 | FileCheck %s --check-prefix=OTHER
// FIRST: 2
// OTHER: weavec: owner-leak at {{.*}}stepped-by-choice.c:[[@LINE+18]]{{(:[0-9]+)?}}: 'first' is taken out of '*at', which owns no block
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct tree {
  int key;
  struct tree *WEAVEC_OWNED left;
  struct tree *WEAVEC_OWNED right;
};

static void drop(struct tree *WEAVEC_OWNED *root, int key) {
  struct tree *WEAVEC_OWNED *at = root;
  struct tree *first = *at; // (Before the walk: it is the root's.)
  while (*at && (*at)->key != key)
    at = key < (*at)->key ? &(*at)->left : &(*at)->right;
  if (!first || first->right)
    return;
  *at = first->left;
  free(first);
}

int main(int argc, char **argv) {
  struct tree *WEAVEC_OWNED root = calloc(1, sizeof *root);
  if (!root)
    abort();
  root->key = 5;
  root->left = calloc(1, sizeof *root);
  if (!root->left)
    abort();
  root->left->key = 2;
  drop(&root, argc > 1 ? atoi(argv[1]) : 0);
  while (root) {
    printf("%d\n", root->key);
    struct tree *WEAVEC_OWNED next = root->left;
    root->left = NULL;
    if (root->right)
      abort();
    free(root);
    root = next;
  }
  return 0;
}
