// RFC 0043, amendment 335: a node goes below a new one that takes its place,
// by a call that may fail; the place has it still then.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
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
bool a1(struct list *l) {
  struct node *n = l->root;
  struct node *in = calloc(1, sizeof *in);
  if (!in)
    return false;
  if (!add(in, n)) {
    drop(in);
    return false;
  }
  l->root = in;
  return true;
}
bool a2(struct node * WEAVEC_OWNED * at) {
  struct node *in = calloc(1, sizeof *in);
  if (!in)
    return false;
  if (!add(in, *at)) {
    drop(in);
    return false;
  }
  *at = in;
  return true;
}
bool a3(struct node * WEAVEC_OWNED * at) {
  struct node *n = *at;
  struct node *in = calloc(1, sizeof *in);
  if (!in)
    return false;
  if (add(in, n)) {
    *at = in;
    return true;
  }
  drop(in);
  return false;
}
bool a4(struct node * WEAVEC_OWNED * at) {
  struct node *n = *at;
  struct node *in = calloc(1, sizeof *in);
  if (!in)
    return false;
  bool ok = add(in, n);
  if (!ok) {
    drop(in);
    return false;
  }
  *at = in;
  return true;
}
bool d1(struct list *l) {
  struct node *n = l->root;
  if (!n)
    return false;
  struct node *in = calloc(1, sizeof *in);
  if (!in)
    return false;
  if (!add(in, n)) {
    drop(in);
    return false;
  }
  l->root = in;
  n = in;
  n->k = 3;
  return true;
}
bool d2(struct list *l, int s) {
  struct node *n = l->root;
  if (!n)
    return false;
  if (s) {
    struct node *in = calloc(1, sizeof *in);
    if (!in)
      return false;
    if (!add(in, n)) {
      drop(in);
      return false;
    }
    l->root = in;
  }
  return true;
}
bool d3(struct node * WEAVEC_OWNED * at, int s) {
  struct node *n = *at;
  if (!n) {
    *at = calloc(1, sizeof *n);
    return *at != NULL;
  }
  if (s) {
    struct node *in = calloc(1, sizeof *in);
    if (!in)
      return false;
    if (!add(in, n)) {
      drop(in);
      return false;
    }
    *at = in;
    n = in;
  }
  return n->k > 0;
}
