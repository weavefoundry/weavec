// RFC 0043 amendment 187: a node is used after a function of the file put it in
// a tree or a list, at a link that it walked to: it borrows what the tree owns
// from there on.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct rec {
  int key, a;
  struct rec *WEAVEC_OWNED left, *WEAVEC_OWNED right;
};
struct tree {
  struct rec *WEAVEC_OWNED root;
};
static struct rec *WEAVEC_OWNED tree, *WEAVEC_OWNED other;

static void walks(struct rec *WEAVEC_OWNED *root, struct rec *WEAVEC_OWNED n) {
  while (*root != NULL)
    root = n->key < (*root)->key ? &(*root)->left : &(*root)->right;
  *root = n;
}
static void in_local(struct tree *t, struct rec *WEAVEC_OWNED n) {
  struct rec *WEAVEC_OWNED *at = &t->root;
  while (*at != NULL)
    at = n->key < (*at)->key ? &(*at)->left : &(*at)->right;
  *at = n;
}
static void recurs(struct rec *WEAVEC_OWNED *root, struct rec *WEAVEC_OWNED n) {
  if (*root == NULL)
    *root = n;
  else if (n->key < (*root)->key)
    recurs(&(*root)->left, n);
  else
    recurs(&(*root)->right, n);
}
static void in_global(struct rec *WEAVEC_OWNED n) {
  struct rec *WEAVEC_OWNED *at = &other;
  while (*at != NULL)
    at = &(*at)->left;
  *at = n;
}
static void may_free(struct rec *WEAVEC_OWNED *root, struct rec *WEAVEC_OWNED n) {
  while (*root != NULL)
    root = &(*root)->left;
  if (n->a != 0)
    free(n);
  else
    *root = n;
}
static void drop(struct rec *WEAVEC_OWNED r) {
  if (r != NULL) {
    drop(r->left);
    drop(r->right);
    free(r);
  }
}
static struct rec *WEAVEC_OWNED make(void) {
  struct rec *r = calloc(1, sizeof *r);
  if (r == NULL)
    abort();
  return r;
}

int used_after_walk(void) {
  struct rec *n = make();
  walks(&tree, n);
  return ++n->a;
}
int used_after_local(struct tree *t) {
  struct rec *n = make();
  in_local(t, n);
  return ++n->a;
}
int used_after_recursion(void) {
  struct rec *n = make();
  recurs(&tree, n);
  return ++n->a;
}
int used_beside(void) {
  struct rec *n = make();
  in_global(n);
  drop(tree);
  tree = NULL;
  return n->a;
}

int after_release(void) {
  struct rec *n = make();
  walks(&tree, n);
  drop(tree);
  tree = NULL;
  return n->a; // expected-error {{'n' points into what 'tree' owned before it was moved to 'drop'}}
}
int after_other_release(void) {
  struct rec *n = make();
  in_global(n);
  drop(other);
  other = NULL;
  return n->a; // expected-error {{'n' points into what 'other' owned before it was moved to 'drop'}}
}
int after_maybe_free(void) {
  struct rec *n = make();
  may_free(&tree, n);
  return n->a; // expected-error {{'n' is used after it was moved to 'may_free'}}
}
