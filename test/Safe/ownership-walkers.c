// RFC 0043 amendment 213: what a walker (`root = &(*root)->left`) found null,
// and that it is above the node that it stopped at.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct tree {
  struct tree *WEAVEC_OWNED left;
  struct tree *WEAVEC_OWNED right;
  int key;
};
static struct tree *WEAVEC_OWNED least(struct tree *WEAVEC_OWNED *root) {
  while ((*root)->left != NULL)
    root = &(*root)->left;
  struct tree *least = *root;
  *root = least->right;
  least->right = NULL;
  return least;
}
void remove_in_place(struct tree *WEAVEC_OWNED *root, int key) {
  while (*root != NULL && (*root)->key != key)
    root = key < (*root)->key ? &(*root)->left : &(*root)->right;
  struct tree *gone = *root;
  if (gone == NULL || gone->right == NULL) return;
  struct tree *l = least(&gone->right);
  l->left = gone->left;
  gone->left = NULL;
  l->right = gone->right;
  gone->right = NULL;
  *root = l;
  free(gone);
}
void remove_detached(struct tree *WEAVEC_OWNED *root, int key) {
  while (*root != NULL && (*root)->key != key)
    root = key < (*root)->key ? &(*root)->left : &(*root)->right;
  struct tree *gone = *root;
  if (gone == NULL || gone->right == NULL) return;
  *root = NULL;
  struct tree *l = least(&gone->right);
  l->left = gone->left;
  gone->left = NULL;
  l->right = gone->right;
  gone->right = NULL;
  *root = l;
  free(gone);
}
/* With no helper: `root` is above `gone`, and stays where it is. */
void lift(struct tree *WEAVEC_OWNED *root) {
  while (*root != NULL && (*root)->key != 3)
    root = &(*root)->right;
  struct tree *gone = *root;
  if (gone == NULL || gone->right == NULL || gone->right->left)
    return;
  struct tree *l = gone->right;
  l->left = gone->left;
  gone->left = NULL;
  gone->right = NULL;
  *root = l;
  free(gone);
}
static struct tree *WEAVEC_OWNED either(struct tree *WEAVEC_OWNED *root, int k) {
  while ((*root)->left != NULL && (*root)->key != k)
    root = &(*root)->left;
  struct tree *l = *root;
  *root = l->right;
  l->right = NULL;
  return l;
}
void use_either(struct tree *WEAVEC_OWNED *r) { struct tree *l = either(r, 4);
// expected-error@+1 {{'l->left' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  l->left = NULL;
  l->right = *r; *r = l; }
int put_below(struct tree *WEAVEC_OWNED *root) {
  while (*root != NULL && (*root)->key != 3)
    root = &(*root)->right;
  struct tree *gone = *root;
  if (gone == NULL || !gone->right || gone->right->left) return 0;
  struct tree *kid = gone->right;
  gone->right = NULL;
  *root = kid;
  kid->left = gone;
  struct tree *t = kid->left;
  kid->left = NULL;
  if (t->left || t->right) abort();
  free(t);
// expected-error@+1 {{'gone' points into what 'kid->left' owned before it was replaced [weavec-safe:stale-borrow]}}
  return gone->key;
}
int in_the_block(struct tree *WEAVEC_OWNED *root) {
  while (*root != NULL && (*root)->key != 3)
    root = &(*root)->right;
  struct tree *gone = *root;
  if (gone == NULL || !gone->right) return 0;
  struct tree *kid = gone->right;
  root = &kid->right;
  if (kid->left || kid->right) return 0;
  gone->right = NULL;
  free(kid);
// expected-error@+1 {{'root' points into what 'kid' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return *root != NULL;
}
static void drop(struct tree *WEAVEC_OWNED t) { if (t) { drop(t->left); drop(t->right); free(t); } }
int dropped(struct tree *WEAVEC_OWNED *root) {
  while (*root != NULL && (*root)->key != 3)
    root = &(*root)->right;
  struct tree *gone = *root;
  if (gone == NULL || !gone->right) return 0;
  struct tree *kid = gone->right;
  drop(gone->left);
  gone->left = NULL;
  int k = kid->key;
  drop(gone->right);
  gone->right = NULL;
// expected-error@+1 {{'kid' points into what 'gone->right' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  return k + gone->key + kid->key;
}
