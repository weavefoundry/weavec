// RFC 0043, amendments 114 to 116: an owner that `?:` chooses, two owners of
// which one is null once a loop over both ends, and a list built through a
// pointer to its last node.
//
// RUN: %weavec_cc -fsyntax-only %s
// RUN: not %weavec_cc -fsyntax-only -DBAD %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:

#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct node {
  int value;
  struct node *WEAVEC_OWNED next;
};
struct node *WEAVEC_OWNED make(int value);
void node_free(struct node *WEAVEC_OWNED n);
void set(struct node *WEAVEC_OWNED *place);

#ifndef BAD

// Behind a node of the function's own.
struct node *WEAVEC_OWNED merge(struct node *WEAVEC_OWNED a,
                                struct node *WEAVEC_OWNED b) {
  struct node first = {0};
  struct node *tail = &first;
  while (a && b) {
    if (a->value <= b->value) {
      tail->next = a;
      struct node *next = a->next;
      a->next = NULL;
      a = next;
    } else {
      tail->next = b;
      struct node *next = b->next;
      b->next = NULL;
      b = next;
    }
    tail = tail->next;
  }
  tail->next = a ? a : b;
  return first.next;
}

// Through the place that the next node goes to.
struct node *WEAVEC_OWNED merge_links(struct node *WEAVEC_OWNED a,
                                      struct node *WEAVEC_OWNED b) {
  struct node *WEAVEC_OWNED head = NULL;
  struct node *WEAVEC_OWNED *link = &head;
  while (a != NULL && b != NULL) {
    if (a->value <= b->value) {
      *link = a;
      struct node *next = a->next;
      a->next = NULL;
      a = next;
    } else {
      *link = b;
      struct node *next = b->next;
      b->next = NULL;
      b = next;
    }
    link = &(*link)->next;
  }
  if (a)
    *link = a;
  else
    *link = b;
  return head;
}

struct node *WEAVEC_OWNED either(struct node *WEAVEC_OWNED a,
                                 struct node *WEAVEC_OWNED b) {
  if (a && b) {
    node_free(b);
    return a;
  }
  return a ? a : b;
}
struct node *WEAVEC_OWNED or_new(struct node *WEAVEC_OWNED a) {
  return a ?: make(0);
}
// What a call in one arm took is gone on that path only.
struct node *WEAVEC_OWNED join(struct node *WEAVEC_OWNED a,
                               struct node *WEAVEC_OWNED b);
struct node *WEAVEC_OWNED all(int count) {
  struct node *whole = NULL;
  for (int i = 0; i < count; i++) {
    struct node *one = make(i);
    whole = whole ? join(whole, one) : one;
  }
  return whole;
}

#else

struct node *WEAVEC_OWNED loses(struct node *WEAVEC_OWNED a,
                                struct node *WEAVEC_OWNED b) {
  // CHECK: ownership-merge.c:[[@LINE+1]]:3: error: returning while 'b' may still own its block{{.*}} [weavec-safe:owner-leak]
  return a ? a : b;
}
// Given another value since.
struct node *WEAVEC_OWNED refilled(struct node *WEAVEC_OWNED a,
                                   struct node *WEAVEC_OWNED b) {
  while (a && b) {
    struct node *next = a->next;
    a->next = NULL;
    node_free(a);
    a = next;
  }
  if (!b)
    b = make(1);
  // CHECK: ownership-merge.c:[[@LINE+1]]:3: error: returning while 'b' may still own its block{{.*}} [weavec-safe:owner-leak]
  return a ? a : b;
}
// Or by a call.
struct node *WEAVEC_OWNED refilled_by(struct node *WEAVEC_OWNED a,
                                      struct node *WEAVEC_OWNED b) {
  while (a && b) {
    struct node *next = a->next;
    a->next = NULL;
    node_free(a);
    a = next;
  }
  set(&b);
  // CHECK: ownership-merge.c:[[@LINE+1]]:3: error: returning while 'b' may still own its block{{.*}} [weavec-safe:owner-leak]
  return a ? a : b;
}
// The node that 'tail' points to is below 'b' again.
void below(struct node *WEAVEC_OWNED a, struct node *WEAVEC_OWNED b) {
  struct node *tail = a;
  node_free(tail->next);
  tail->next = b;
  struct node *WEAVEC_OWNED n = tail->next;
  tail->next = NULL;
  node_free(b->next);
  b->next = a;
  struct node *gone = b->next;
  b->next = NULL;
  node_free(gone);
  // CHECK: ownership-merge.c:[[@LINE+1]]:3: error: 'tail' points into what 'gone' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]
  tail->value = 1;
  node_free(n);
}
void mixed(struct node *given, int copy) {
  struct node *n = copy ? make(1) : given;
  // CHECK: ownership-merge.c:[[@LINE+1]]:3: error: 'n' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]
  n->value = 2;
}

#endif
