// RFC 0043 amendment 26: what a call leaves in the owners below its argument
// is known by its result, also where the result is an owner local of the
// callee: null leaves the list empty, and a node may leave the rest there.
// RUN: not %weavec_cc -fweavec-safe -fsyntax-only -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdlib.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
};
struct queue {
  struct node *WEAVEC_OWNED head;
};
void node_free(struct node *WEAVEC_OWNED n);

static struct node *WEAVEC_OWNED pop(struct queue *q) {
  struct node *WEAVEC_OWNED n = q->head;
  if (!n)
    return NULL;
  q->head = n->next;
  n->next = NULL;
  return n;
}
// CHECK-NOT: error:
// The loop ends when the queue is empty.
void close(struct queue *WEAVEC_OWNED q) {
  struct node *WEAVEC_OWNED n;
  while ((n = pop(q)))
    node_free(n);
  free(q);
}
void clear(struct queue *WEAVEC_DROPS q) {
  struct node *WEAVEC_OWNED n;
  while ((n = pop(q)) != NULL)
    node_free(n);
}
void early(struct queue *WEAVEC_OWNED q, int count) {
  struct node *WEAVEC_OWNED n;
  while ((n = pop(q))) {
    node_free(n);
    if (--count == 0) {
      // CHECK: [[@LINE+1]]:12: error: 'q->head' may still own its block when 'q' is released [weavec-safe:owner-leak]
      free(q);
      return;
    }
  }
  free(q);
}
void once(struct queue *WEAVEC_OWNED q) {
  struct node *WEAVEC_OWNED n;
  if ((n = pop(q))) {
    node_free(n);
    // CHECK: [[@LINE+1]]:10: error: 'q->head' may still own its block when 'q' is released [weavec-safe:owner-leak]
    free(q);
    return;
  }
  free(q);
}
void over(struct queue *q) {
  struct node *WEAVEC_OWNED n;
  if ((n = pop(q)))
    // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: 'q->head' is assigned over while it may still own its block [weavec-safe:owner-leak]
    q->head = n;
}
// CHECK: 3 errors generated
