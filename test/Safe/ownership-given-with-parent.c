// insert(n->left, n, key) takes the block of a link and is given the node
// beside it, which it keeps in the link back of a new node and never follows
// (RFC 0043, amendment 357).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct node {
  struct node *WEAVEC_OWNED left, *WEAVEC_OWNED right, *up;
  int key;
};
static struct node *WEAVEC_OWNED make(struct node *WEAVEC_ESCAPES up, int key) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->up = up;
  n->key = key;
  return n;
}
static struct node *WEAVEC_OWNED rotate(struct node *WEAVEC_OWNED n) {
  struct node *r = n->right;
  if (!r)
    return n;
  n->right = r->left;
  if (n->right)
    n->right->up = n;
  r->up = n->up;
  r->left = n;
  n->up = r;
  return r;
}
static struct node *WEAVEC_OWNED insert(struct node *WEAVEC_OWNED n,
                                        struct node *WEAVEC_ESCAPES up,
                                        int key) {
  if (!n)
    return make(up, key);
  if (key < n->key)
    n->left = insert(n->left, n, key);
  else
    n->right = insert(n->right, n, key);
  return rotate(n);
}
void inserts(struct node * WEAVEC_OWNED * root, int key) {
  *root = insert(*root, NULL, key);
}
/* These reach the parent, whose link has no block while they run. */
static struct node *WEAVEC_OWNED looks_up(struct node *WEAVEC_OWNED n,
                                          struct node *WEAVEC_ESCAPES up,
                                          int key) {
  if (!n)
    return make(up, key);
  n->up = up;
  n->key = n->up && n->up->left ? n->up->left->key : 0;
// expected-error@+1 {{'n' is passed to 'looks_up' while 'n->left' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  n->left = looks_up(n->left, n, key);
  return n;
}
static struct node *WEAVEC_OWNED walks_up(struct node *WEAVEC_OWNED n,
                                          struct node *WEAVEC_ESCAPES up,
                                          int key) {
  if (!n)
    return make(up, key);
  n->up = up;
  for (struct node *at = n; at->up; at = at->up)
    key++;
// expected-error@+1 {{'n' is passed to 'walks_up' while 'n->left' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  n->left = walks_up(n->left, n, key);
  return n;
}
void looked(struct node * WEAVEC_OWNED * root, int key) {
  *root = walks_up(looks_up(*root, NULL, key), NULL, key);
}
