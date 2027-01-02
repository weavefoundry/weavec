// RFC 0043, amendment 335: such a place that is not set again, or is read or
// given again after the call.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct node {
  int k;
  struct node *WEAVEC_OWNED kid, *WEAVEC_OWNED other;
};
void drop(struct node *WEAVEC_OWNED n);
struct list {
  struct node *WEAVEC_OWNED root;
};
bool add(struct node *in, struct node *WEAVEC_OWNED_IF(return == true) kid);
bool add(struct node *in, struct node *WEAVEC_OWNED_IF(return == true) kid) {
  if (in->k > 3)
    return false;
  drop(in->kid);
  in->kid = kid;
  return true;
}
// The place is not set again.
bool b1(struct node * WEAVEC_OWNED * at) {
  struct node *n = *at;
  struct node *in = calloc(1, sizeof *in);
  if (!in)
    return false;
  if (!add(in, n)) {
    drop(in);
    return false;
  }
  drop(in);
// expected-error@+1 {{'*at' is left moved when 'b1' returns [weavec-safe:owner-moved]}}
  return true;
}
// It is read before it is set.
bool b2(struct list *l) {
  struct node *n = l->root;
  struct node *in = calloc(1, sizeof *in);
  if (!in)
    return false;
  if (!add(in, n)) {
    drop(in);
    return false;
  }
// expected-error@+1 {{'l->root' is used after it was moved to 'add' [weavec-safe:owner-moved]}}
  in->k = l->root->k;
  l->root = in;
  return true;
}
bool b3(struct list *l) {
  struct node *n = l->root;
  struct node *in = calloc(1, sizeof *in);
  if (!in)
    return false;
  if (!add(in, n)) {
    drop(in);
// expected-error@+1 {{'l->root' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    l->root = NULL;
    return false;
  }
  l->root = in;
  return true;
}
// The node that it was moved into is released.
int b4(struct list *l) {
  struct node *n = l->root;
  struct node *in = calloc(1, sizeof *in);
  if (!in)
    return 0;
  if (!add(in, n)) {
    drop(in);
    return 0;
  }
  l->root = NULL;
  drop(in);
// expected-error@+1 {{'n' points into what 'l->root' owned before it was moved to 'add' [weavec-safe:stale-borrow]}}
  return n->k;
}
// Given twice.
bool b5(struct list *l) {
  struct node *n = l->root;
  struct node *in = calloc(1, sizeof *in);
  if (!in)
// expected-error@+2 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
// expected-error@+1 {{'l->root' is left moved when 'b5' returns [weavec-safe:owner-moved]}}
    return false;
  if (!add(in, n)) {
    drop(in);
// expected-error@+2 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
// expected-error@+1 {{'l->root' is left moved when 'b5' returns [weavec-safe:owner-moved]}}
    return false;
  }
  l->root = in;
// expected-error@+1 {{'n' is given up again after it was moved to 'add' [weavec-safe:owner-moved]}}
  drop(n);
  return true;
}
// It is assigned although the call took nothing.
bool b6(struct list *l) {
  struct node *n = l->root;
  struct node *in = calloc(1, sizeof *in);
  if (!in)
    return false;
  bool ok = add(in, n);
// expected-error@+1 {{'l->root' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  l->root = in;
  return ok;
}
int a5(struct list *l) {
  struct node *n = l->root;
  struct node *in = calloc(1, sizeof *in);
  if (!in)
    return 0;
  if (!add(in, n)) {
    drop(in);
    return 0;
  }
  l->root = in;
// expected-error@+1 {{'n' points into what 'l->root' owned before it was moved to 'add' [weavec-safe:stale-borrow]}}
  return n->k;
}
bool b7(struct list *l) {
  struct node *n = l->root;
  struct node *in = calloc(1, sizeof *in);
  if (!in)
// expected-error@+2 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
// expected-error@+1 {{'l->root' is left moved when 'b7' returns [weavec-safe:owner-moved]}}
    return false;
  if (!add(in, n)) {
    drop(in);
// expected-error@+2 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
// expected-error@+1 {{'l->root' is left moved when 'b7' returns [weavec-safe:owner-moved]}}
    return false;
  }
// expected-error@+1 {{'n' is given up again after it was moved to 'add' [weavec-safe:owner-moved]}}
  if (!add(in, n))
// expected-error@+2 {{returning while 'in' may still own its block [weavec-safe:owner-leak]}}
// expected-error@+1 {{'l->root' is left moved when 'b7' returns [weavec-safe:owner-moved]}}
    return false;
  l->root = in;
  return true;
}
