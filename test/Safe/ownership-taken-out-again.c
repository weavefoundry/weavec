// A function that takes a node out of its list and returns it leaves the
// block to the pointer that it was given, where the caller drops the result;
// and the root of a tree is in no list (RFC 0043, amendment 257).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct node {
  char *WEAVEC_OWNED name;
  struct node *parent;
  struct node *WEAVEC_OWNED child;
  struct node *WEAVEC_OWNED sibling;
  int k;
} node;
typedef struct fs {
  node *WEAVEC_OWNED root;
} fs;
static void node_free(node *WEAVEC_OWNED n) {
  node *c = n->child;
  while (c) {
    node *s = c->sibling;
    c->sibling = NULL;
    node_free(c);
    c = s;
  }
  n->child = NULL;
  free(n->name);
  free(n);
}
static node *WEAVEC_OWNED detach(node *WEAVEC_DROPS n) {
  node **at = &n->parent->child;
  while (*at != n)
    at = &(*at)->sibling;
  *at = n->sibling;
  n->sibling = NULL;
  n->parent = NULL;
  return n;
}
void a1(node *WEAVEC_DROPS n) {
  detach(n);
  node_free(n);
}
void a2(node *WEAVEC_DROPS n) {
  node *m = detach(n);
  node_free(m);
}
// expected-error@+3 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
// expected-error@+2 {{returning while 'n->name' may still own its block, and 'n' is WEAVEC_DROPS [weavec-safe:owner-leak]}}
// expected-error@+1 {{returning while 'n->child' may still own its block, and 'n' is WEAVEC_DROPS [weavec-safe:owner-leak]}}
void a3(node *WEAVEC_DROPS n) { detach(n); }
void a4(node *WEAVEC_DROPS n) {
  detach(n);
  node_free(n);
// expected-error@+1 {{'n' is used after it was moved to 'node_free' [weavec-safe:owner-moved]}}
  n->k = 1;
}
void a5(node *WEAVEC_DROPS n) {
  if (n->k)
    detach(n);
// expected-error@+1 {{'n' is used after it was taken out of the place that owns it on some paths only [weavec-safe:owner-moved]}}
  node_free(n);
}
void a6(node *WEAVEC_DROPS n) {
  detach(n);
  detach(n);
// expected-error@+3 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
// expected-error@+2 {{returning while 'n->name' may still own its block, and 'n' is WEAVEC_DROPS [weavec-safe:owner-leak]}}
// expected-error@+1 {{returning while 'n->child' may still own its block, and 'n' is WEAVEC_DROPS [weavec-safe:owner-leak]}}
}
void a9(node *WEAVEC_DROPS n) {
  (void)detach(n);
  node_free(n);
}
void b1(fs *f) {
  node_free(f->root);
  f->root = NULL;
}
void b2(fs *f) {
  if (f->root)
    node_free(f->root);
// expected-error@+1 {{'f' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
  free(f);
// expected-error@+1 {{'f->root' is left moved when 'b2' returns [weavec-safe:owner-moved]}}
}
void b3(node *WEAVEC_OWNED n) { node_free(n); }
void b4(node *n) {
  node_free(n->child);
  n->child = NULL;
}
void b5(node *n) {
  node *c = n->child;
  if (!c)
    return;
  n->child = NULL;
  node_free(c);
}
