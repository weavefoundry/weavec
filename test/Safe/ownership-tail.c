// RFC 0043 §3: a list built at its tail: the head and the links own, and the
// tail only borrows; a tail that says it owns is told so.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe %s
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -fno-caret-diagnostics -DOWNS %s 2>&1 | FileCheck %s
#include <stdlib.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  int v;
};
struct node *WEAVEC_OWNED node_new(int v) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->v = v;
  return n;
}

#ifndef OWNS
struct node *WEAVEC_OWNED by_test(int count) {
  struct node *head = NULL, *end = NULL;
  for (int i = 0; i < count; i++) {
    struct node *n = node_new(i);
    if (!head)
      head = n;
    else
      end->next = n;
    end = n;
  }
  return head;
}
struct node *WEAVEC_OWNED chained(int count) {
  struct node *head = NULL, *end = NULL;
  for (int i = 0; i < count; i++) {
    struct node *n = node_new(i);
    if (!head)
      end = head = n;
    else
      end = end->next = n;
  }
  return head;
}
struct node *WEAVEC_OWNED stepped(int count) {
  struct node first = {0};
  struct node *end = &first;
  for (int i = 0; i < count; i++) {
    end->next = node_new(i);
    end = end->next;
  }
  return first.next;
}
#else
struct queue {
  struct node *WEAVEC_OWNED head;
  struct node *WEAVEC_OWNED tail;
};
void put(struct queue *q, int v) {
  struct node *n = node_new(v);
  if (q->head)
    abort();
  q->head = n;
  // CHECK: :[[@LINE+2]]:{{[0-9]+}}: error: 'n' is given up again after it was moved into 'q->head' [weavec-safe:owner-moved]
  // CHECK-NEXT: :[[@LINE-2]]:{{[0-9]+}}: note: moved here: that place owns the block now, and 'n' only points to it; if 'q->tail' is a second way to the block, declare it without WEAVEC_OWNED
  q->tail = n;
}
#endif
