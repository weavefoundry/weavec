// RFC 0043: a binary search tree, freed by recursion, written as a C programmer would,
// with no annotation but the owners and the counts; it runs clean.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct tree {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL key;
  int count;
  struct tree *WEAVEC_OWNED left;
  struct tree *WEAVEC_OWNED right;
};

void tree_free(struct tree *WEAVEC_OWNED t) {
  if (t == NULL)
    return;
  tree_free(t->left);
  tree_free(t->right);
  free(t->key);
  free(t);
}

struct tree *WEAVEC_OWNED tree_insert(struct tree *WEAVEC_OWNED t,
                                      const char *WEAVEC_NULL_TERMINATED key) {
  if (t == NULL) {
    t = calloc(1, sizeof(struct tree));
    if (t == NULL)
      return NULL;
    t->key = strdup(key);
    t->count = 1;
    return t;
  }
  int c = t->key ? strcmp(key, t->key) : 0;
  if (c < 0)
    t->left = tree_insert(t->left, key);
  else if (c > 0)
    t->right = tree_insert(t->right, key);
  else
    t->count++;
  return t;
}

int tree_add(struct tree *WEAVEC_OWNED *root, const char *WEAVEC_NULL_TERMINATED key) {
  while (*root) {
    int c = (*root)->key ? strcmp(key, (*root)->key) : 0;
    if (c == 0) {
      (*root)->count++;
      return 0;
    }
    root = c < 0 ? &(*root)->left : &(*root)->right;
  }
  struct tree *n = calloc(1, sizeof *n);
  if (!n)
    return -1;
  n->key = strdup(key);
  if (!n->key) {
    free(n);
    return -1;
  }
  n->count = 1;
  *root = n;
  return 0;
}

struct tree *WEAVEC_OWNED tree_remove_min(struct tree *WEAVEC_OWNED *t) {
  while (*t && (*t)->left)
    t = &(*t)->left;
  struct tree *WEAVEC_OWNED min = *t;
  *t = NULL;
  if (!min)
    return NULL;
  *t = min->right;
  min->right = NULL;
  return min;
}

void tree_print(const struct tree *t) {
  if (!t)
    return;
  tree_print(t->left);
  if (t->key)
    printf("%s:%d ", t->key, t->count);
  tree_print(t->right);
}

int tree_height(const struct tree *t) {
  if (!t)
    return 0;
  int l = tree_height(t->left), r = tree_height(t->right);
  return 1 + (l > r ? l : r);
}

int main(void) {
  struct tree *t = NULL;
  t = tree_insert(t, "m");
  t = tree_insert(t, "c");
  t = tree_insert(t, "x");
  if (tree_add(&t, "a") || tree_add(&t, "c")) {
    tree_free(t);
    return 1;
  }
  tree_print(t);
  printf("h=%d\n", tree_height(t));
  tree_free(tree_remove_min(&t));
  tree_print(t);
  puts("");
  tree_free(t);
  return 0;
}
