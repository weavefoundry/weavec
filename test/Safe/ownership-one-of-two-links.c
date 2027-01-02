// What a local was picked from with a test is one of two links: the other
// still owns its block (RFC 0043, amendment 348).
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
void e1(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  struct node *keep = parent->second;
  struct node *grand = parent->parent;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
// expected-error@+1 {{'parent->first' may still own its block when 'parent' is released [weavec-safe:owner-leak]}}
  free(parent);
}
void e2(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  struct node *grand = parent->parent;
  if (!grand)
    w->root = parent->second;
  else if (grand->first == parent)
    grand->first = parent->second;
  else
    grand->second = parent->second;
// expected-error@+1 {{'parent->first' may still own its block when 'parent' is released [weavec-safe:owner-leak]}}
  free(parent);
}
void e3(struct window *w, struct node *n, int c) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  struct node *keep = c ? parent->second : parent->first;
  struct node *grand = parent->parent;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
// expected-error@+2 {{'parent->first' may still own its block when 'parent' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'parent->second' may still own its block when 'parent' is released [weavec-safe:owner-leak]}}
  free(parent);
}
void e4(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
// expected-error@+2 {{'parent->second' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'parent->first' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  if (!grand)
// expected-error@+1 {{returning while 'keep' may still own its block [weavec-safe:owner-leak]}}
    return;
  if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
// expected-error@+2 {{'parent->first' may still own its block when 'parent' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'parent->second' may still own its block when 'parent' is released [weavec-safe:owner-leak]}}
  free(parent);
}
void e5(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
// expected-error@+2 {{'parent->second' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'parent->first' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  if (!grand)
// expected-error@+1 {{returning while 'keep' may still own its block [weavec-safe:owner-leak]}}
    return;
  if (grand->first == parent)
    grand->first = keep;
  else
// expected-error@+1 {{returning while 'keep' may still own its block [weavec-safe:owner-leak]}}
    return;
// expected-error@+2 {{'parent->first' may still own its block when 'parent' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'parent->second' may still own its block when 'parent' is released [weavec-safe:owner-leak]}}
  free(parent);
}
void e6(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent || parent->parent)
    return;
  struct node *keep = parent->first == n ? parent->second : parent->first;
  w->root = keep;
// expected-error@+2 {{'parent->first' may still own its block when 'parent' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'parent->second' may still own its block when 'parent' is released [weavec-safe:owner-leak]}}
  free(parent);
}
void picked(struct window *w) {
  struct node *parent = w->root;
  struct node *keep = parent->first ? parent->first : parent->second;
  w->root = keep;
  free(parent);
}
