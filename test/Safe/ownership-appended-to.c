// The root of a tree whose function links each node to the last one: whether
// its own link owns a block is asked where it is released (RFC 0043,
// amendment 341).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct node {
  int k;
  struct node *WEAVEC_OWNED first, *last, *WEAVEC_OWNED next, *prev, *up;
};
void node_free(struct node *WEAVEC_OWNED n);
struct node *WEAVEC_OWNED node_new(int k);
static void append(struct node *WEAVEC_ESCAPES up,
                   struct node *WEAVEC_OWNED n) {
  n->up = up;
  n->prev = up->last;
  if (up->last)
    up->last->next = n;
  else
    up->first = n;
  up->last = n;
}
static void node_end(struct node *WEAVEC_OWNED n) {
  if (!n)
    return;
  struct node *c = n->first;
  while (c) {
    struct node *next = c->next;
    node_end(c);
    c = next;
  }
  free(n);
}
void t2(void) {
  struct node *root = calloc(1, sizeof *root);
  if (!root)
    return;
  append(root, node_new(1));
  append(root, node_new(2));
  node_end(root);
}
void t3(void) {
  struct node *root = calloc(1, sizeof *root);
  if (!root)
    return;
  append(root, node_new(1));
  append(root, node_new(2));
  node_free(root);
}
void t4(void) {
  struct node *root = node_new(3);
  append(root, node_new(1));
  append(root, node_new(2));
  node_end(root);
}
// It may be the node itself.
static void after(struct node *WEAVEC_ESCAPES at, struct node *WEAVEC_OWNED n) {
  while (at->next)
    at = at->next;
  at->next = n;
}
void b1(void) {
  struct node *root = node_new(3);
  after(root, node_new(1));
// expected-error@+1 {{'root->next' is in the block that is released by 'node_end' while it may still own its block [weavec-safe:owner-leak]}}
  node_end(root);
}
static void after2(struct node *WEAVEC_ESCAPES up,
                   struct node *WEAVEC_OWNED n) {
  struct node *at = up;
  while (at->next)
    at = at->next;
  at->next = n;
}
void b2(void) {
  struct node *root = node_new(3);
  after2(root, node_new(1));
// expected-error@+1 {{'root->next' is in the block that is released by 'node_end' while it may still own its block [weavec-safe:owner-leak]}}
  node_end(root);
}
