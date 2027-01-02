// RFC 0043 amendment 350: a node with no parent is the root, so the place
// that is set to null beside its release was its own. The compiler compares
// the two when the program runs.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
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
void a1(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    w->root = NULL;
    node_free(n);
    return;
  }
}
void a2(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return;
  }
}
void a3(struct window *w, struct node *n) {
  struct node *p = n->parent;
  if (!p)
    w->root = NULL;
  else if (p->first == n)
    p->first = NULL;
  else
    p->second = NULL;
  node_free(n);
}
void a4(struct window *w, struct node *n) {
  struct node *p = n->parent;
  if (!p)
    w->root = NULL;
  else if (p->first == n)
    p->first = NULL;
  else
    p->second = NULL;
// expected-error@+2 {{'n->first' may still own its block when 'n' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'n->second' may still own its block when 'n' is released [weavec-safe:owner-leak]}}
  free(n);
}
void a5(struct window *w, struct node *n) {
  if (!n->parent) {
    w->root = NULL;
    w->focus = NULL;
  } else
    return;
// expected-error@+1 {{argument 1 of 'node_free' is an owner and 'n' is borrowed for this call [weavec-safe:owner-source]}}
  node_free(n);
}
void a6(struct window *w, struct node *n) {
  if (w->root == n) {
    node_free(n);
    w->root = NULL;
  }
}
void a7(struct window *w, struct node *n) {
  if (w->root == n) {
    w->root = NULL;
    node_free(n);
  }
}
struct window w0;
void a8(struct node *n) {
  if (!n->parent) {
    node_free(n);
    w0.root = NULL;
  }
}
void a9(struct node *n) {
  if (!n->parent) {
    w0.root = NULL;
    node_free(n);
  }
}
