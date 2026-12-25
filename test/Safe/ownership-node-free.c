// RFC 0043, amendments 112, 113 and 117: `free(n)` in a function that knows
// nothing of `n->next`: the calls of a static one are looked at, and another's
// link is compared with null when the program runs
// (Guards/release-owner-link.c); and a local that says it is an owner, which
// borrows until the place it was read from is assigned.
//
// RUN: %weavec_cc -fsyntax-only %s
// RUN: not %weavec_cc -fsyntax-only -DBAD %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:

#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct node {
  char *WEAVEC_OWNED name;
  struct node *WEAVEC_OWNED next;
};
struct list {
  struct node *WEAVEC_OWNED head;
};
struct node *WEAVEC_OWNED pop_elsewhere(struct list *l);

#ifndef BAD

static void drop(struct node *WEAVEC_OWNED n) {
  if (!n)
    return;
  free(n->name);
  free(n);
}
void clear(struct list *l) {
  while (l->head) {
    struct node *n = l->head;
    l->head = n->next;
    n->next = NULL;
    drop(n);
  }
}
void node_free(struct node *WEAVEC_OWNED n) {
  if (!n)
    return;
  free(n->name);
  free(n);
}
void one(struct list *l) {
  struct node *n = pop_elsewhere(l);
  if (!n)
    return;
  free(n->name);
  free(n);
}

// 'next' and 'n' borrow until the place each was read from is assigned.
void pop(struct list *l) {
  struct node *WEAVEC_OWNED n = l->head;
  if (!n)
    return;
  l->head = l->head->next;
  n->next = NULL;
  node_free(n);
}
void reverse(struct list *l) {
  struct node *WEAVEC_OWNED prev = NULL;
  struct node *WEAVEC_OWNED cur = l->head;
  while (cur) {
    struct node *WEAVEC_OWNED next = cur->next;
    cur->next = prev;
    prev = cur;
    cur = next;
  }
  l->head = prev;
}
void reverse_plain(struct list *l) {
  struct node *prev = NULL, *cur = l->head;
  while (cur) {
    struct node *next = cur->next;
    cur->next = prev;
    prev = cur;
    cur = next;
  }
  l->head = prev;
}

#else

static void drop(struct node *WEAVEC_OWNED n) {
  if (!n)
    return;
  free(n->name);
  // CHECK: ownership-node-free.c:[[@LINE+2]]:8: error: 'n->next' may still own its block when 'n' is released [weavec-safe:owner-leak]
  // CHECK: ownership-node-free.c:[[@LINE+6]]:{{[0-9]+}}: note: this call gives it a block whose 'next' may own one; release 'n->next' first
  free(n);
}
void loses_rest(struct list *l) {
  struct node *n = l->head;
  l->head = NULL;
  drop(n);
}

// What else a node owns, and what is known to be there.
void leaves_name(struct node *WEAVEC_OWNED n) {
  // CHECK: ownership-node-free.c:[[@LINE+1]]:8: error: 'n->name' may still own its block when 'n' is released [weavec-safe:owner-leak]
  free(n);
}
void node_free(struct node *WEAVEC_OWNED n) {
  free(n->name);
  free(n);
}
void known(struct node *WEAVEC_OWNED n, struct node *WEAVEC_OWNED rest) {
  n->next = rest;
  // CHECK: ownership-node-free.c:[[@LINE+1]]:13: error: 'n->next' is in the block that is released by 'node_free' while it may still own its block [weavec-safe:owner-leak]
  node_free(n);
}

#endif
