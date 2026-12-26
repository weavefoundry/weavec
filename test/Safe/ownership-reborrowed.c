// RFC 0043 amendment 124: a local read below another, and what a function of
// another file says is below its argument, may change without ending what is
// above; the other way round ends them.
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe %s 2>&1 | FileCheck %s --implicit-check-not=error:
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  struct node *WEAVEC_OWNED child;
};
struct node *add(struct node *to WEAVEC_LIFETIMEBOUND);
void change(struct node *to);

void nested(struct node *root) {
  struct node *outer = add(root);
  struct node *inner = add(outer);
  add(inner);
  add(inner);
  add(outer);
}
void member(struct node *root) {
  struct node *outer = add(root);
  struct node *inner = outer->child;
  if (!inner)
    return;
  change(inner);
  change(outer);
}
void parentFirst(struct node *root) {
  struct node *outer = add(root);
  struct node *inner = add(outer);
  change(outer);
  // CHECK: [[@LINE+1]]:10: error: 'inner' may point into what 'outer' owned before the call to 'change', which may release or replace it [weavec-safe:stale-borrow]
  change(inner);
}
void siblings(struct node *root) {
  struct node *first = add(root);
  // CHECK: [[@LINE+3]]:10: error: 'first' was taken from 'root' before the call to 'add', which may release or replace what 'root' owns [weavec-safe:stale-borrow]
  struct node *second = add(root);
  change(second);
  change(first);
}
void moved(struct node *root) {
  struct node *outer = add(root);
  struct node *inner = add(outer);
  outer = add(root);
  // CHECK: [[@LINE+1]]:10: error: 'inner'{{.*}}[weavec-safe:stale-borrow]
  change(inner);
}
