// RFC 0066 §5: <weavec/arena.h>: nodes that point to one another, whose arena
// each call that makes one leaves as it is.
// RUN: %weavec_cc -fweavec-safe -fsyntax-only -Xclang -verify %s
// RUN: %weavec_cc -std=gnu99 -Wall -Wextra -Werror -fsyntax-only -DGUARDED %s
#include <weavec/arena.h>

struct node {
  int op;
  struct node *left, *right;
  const char *name;
};
struct node *pair(struct weavec_arena *WEAVEC_ESCAPES a, int op) {
  struct node *left = weavec_arena_new(a, struct node);
  struct node *right = weavec_arena_new(a, struct node);
  struct node *both = weavec_arena_new(a, struct node);
  left->name = weavec_arena_strdup(a, "left");
  int *counts = weavec_arena_array(a, int, 10);
  counts[3] = op;
  both->op = counts[3];
  both->left = left;
  both->right = right;
  return both;
}
#ifndef GUARDED
int used(void) {
  struct weavec_arena a = {0};
  struct node *n = pair(&a, 1);
  struct node *m = pair(&a, 2);
  n->left->left = m;
  const int op = n->op;
  weavec_arena_free(&a);
  return op + m->op; // expected-error {{'m' was taken from 'a' before the call to 'weavec_arena_free'}} expected-note@-1 {{'weavec_arena_free' releases what 'a' owns: use 'm' before the call}} expected-note {{'weavec explain stale-borrow'}}
}
struct node *left(void) {
  struct weavec_arena a = {0};
  return pair(&a, 1); // expected-error {{returning while 'a' may still own blocks [weavec-safe:owner-leak]}} expected-note {{'a' owns one since here ('a.blocks'); release what it owns before this: 'weavec_arena_free(&a);'}}
}
#endif
