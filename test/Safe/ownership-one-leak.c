// RFC 0043 amendment 107: a leak is one error, where it is: what a function
// loses, its callers do not lose again. Where one path to it loses the block
// and others do not, the error says when.
//
// RUN: not %weavec_cc -fsyntax-only %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:
#include <stddef.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct node {
  struct node *WEAVEC_OWNED next;
  struct node *prev;
  struct node *WEAVEC_OWNED child;
  double value;
};
extern struct node *WEAVEC_OWNED node_new(double value);
extern void nodes_free(struct node *WEAVEC_OWNED n);

static void suffix(struct node *WEAVEC_ESCAPES last,
                   struct node *WEAVEC_OWNED n) {
  last->next = n;
  n->prev = last;
}
static int add(struct node *a, struct node *WEAVEC_OWNED n) {
  if (!n || !a) {
    nodes_free(n);
    return 0;
  }
  if (!a->child) {
    a->child = n;
    n->prev = n;
    return 1;
  }
  if (a->child->prev) {
    suffix(a->child->prev, n);
    a->child->prev = n;
  }
  // CHECK: :[[#@LINE+1]]:3: error: returning while 'n' may still own its block, when 'a->child->prev' is null [weavec-safe:owner-leak]
  return 1;
}
// (Neither it nor its caller is told of the leak above.)
static int add_as(struct node *a, double value, struct node *WEAVEC_OWNED n) {
  if (!n)
    return 0;
  n->value = value;
  return add(a, n);
}
struct node *two(struct node *a) {
  struct node *n = node_new(1);
  if (!n)
    return NULL;
  add_as(a, 2, n);
  struct node *m = node_new(3);
  if (!m)
    return NULL;
  add(a, m);
  return NULL;
}
