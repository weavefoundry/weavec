// The sibling of a node that leaves a tree takes the place of their parent
// (RFC 0043, amendment 347).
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
void close_tern(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(n);
  free(parent);
}
void close_if(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  struct node *keep;
  if (parent->second == n)
    keep = parent->first;
  else
    keep = parent->second;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(n);
  free(parent);
}
void close_ne(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  struct node *keep;
  if (n != parent->first)
    keep = parent->first;
  else
    keep = parent->second;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(n);
  free(parent);
}
void close_flag(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  bool left = parent->first == n;
  struct node *keep = left ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(n);
  free(parent);
}
void close_nflag(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  bool right = n != parent->first;
  struct node *keep = !right ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(n);
  free(parent);
}
// Without a local for what stays.
void close_direct(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  if (parent->first == n)
    w->root = parent->second;
  else
    w->root = parent->first;
  node_free(n);
  free(parent);
}
// A window with the focus.
void close_focused(struct window *w) {
  struct node *n = w->focus;
  struct node *parent = n->parent;
  if (!parent)
    return;
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  struct node *at = keep;
  while (at->first)
    at = at->first;
  w->focus = at;
  node_free(n);
  free(parent);
}
// What is wrong stays an error.
void read_after(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
// expected-error@+1 {{'parent->first' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
// expected-error@+1 {{'n' is given up while 'parent->first' still owns its block [weavec-safe:owner-moved]}}
  node_free(n);
  w->root->key = parent->first->key;
// expected-error@+1 {{'parent->first' may still own its block when 'parent' is released [weavec-safe:owner-leak]}}
  free(parent);
}
void read_n_after(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(n);
  free(parent);
// expected-error@+1 {{'n' is used after it was moved to 'node_free' [weavec-safe:owner-moved]}}
  w->root->key = n->key;
}
void released_twice(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
// expected-error@+2 {{'parent->second' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'parent->first' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
// expected-error@+1 {{'n' is given up while 'parent->first' still owns its block [weavec-safe:owner-moved]}}
  node_free(n);
  node_free(parent);
}
void not_stored(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  struct node *keep = parent->first == n ? parent->second : parent->first;
// expected-error@+1 {{'n' is given up while 'parent->first' still owns its block [weavec-safe:owner-moved]}}
  node_free(n);
// expected-error@+1 {{'parent' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
  free(parent);
}
void kept_released(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
// expected-error@+2 {{'parent->first' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'parent->second' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(n);
// expected-error@+1 {{'keep' is given up again after it was moved into 'grand->second' [weavec-safe:owner-moved]}}
  node_free(keep);
  free(parent);
}
void n_forgotten(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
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
void parent_forgotten(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
// expected-error@+2 {{'parent->second' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'parent->first' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
// expected-error@+1 {{'n' is given up while 'parent->first' still owns its block [weavec-safe:owner-moved]}}
  node_free(n);
// expected-error@+1 {{'parent' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
void both_stored(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  struct node *keep;
  if (parent->second == n)
    keep = parent->first;
  else
    keep = parent->second;
  w->root = keep;
  w->focus = keep;
  node_free(n);
  free(parent);
// expected-error@+1 {{argument 1 of 'node_free' is an owner and 'w->focus' is a reference, not an owner [weavec-safe:owner-source]}}
  node_free(w->focus);
}
void stepped(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
// expected-error@+2 {{'parent->second' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'parent->first' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  struct node *keep = parent->first == n ? parent->second : parent->first;
  w->root = keep;
// expected-error@+1 {{'parent' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  parent = parent->parent;
// expected-error@+2 {{'n' points into what 'parent' owned before it was replaced [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'n' is given up while 'parent->first' still owns its block [weavec-safe:owner-moved]}}
  node_free(n);
// expected-error@+1 {{'parent' is given up and only borrows 'parent->parent' [weavec-safe:owner-source]}}
  free(parent);
}
void wrong_one(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent)
    return;
  struct node *keep = parent->first == n ? parent->second : parent->first;
// expected-error@+2 {{'n' is given up while 'parent->first' still owns its block [weavec-safe:owner-moved]}}
// expected-error@+1 {{'w->root' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  w->root = n;
// expected-error@+1 {{'n' is given up while 'parent->first' still owns its block [weavec-safe:owner-moved]}}
  node_free(n);
// expected-error@+1 {{'parent' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
  free(parent);
}
// Three links: the other two are not told apart.
struct three {
  int key;
  struct three *parent;
  struct three *WEAVEC_OWNED a, *WEAVEC_OWNED b, *WEAVEC_OWNED c;
};
static void three_free(struct three *WEAVEC_OWNED n) {
  if (!n)
    return;
  three_free(n->a);
  three_free(n->b);
  three_free(n->c);
  free(n);
}
struct three *WEAVEC_OWNED three_close(struct three *n) {
  struct three *parent = n->parent;
  struct three *keep = parent->a == n ? parent->b : parent->a;
// expected-error@+1 {{'n' is given up while 'parent->a' still owns its block [weavec-safe:owner-moved]}}
  three_free(n);
// expected-error@+1 {{'parent' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
  free(parent);
  return keep;
}
