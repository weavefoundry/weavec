// RFC 0061, amendment 67: a function that gives an owner back is no destructor:
// what its struct still owns is released by the function that says so.
//
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe %s 2>&1 | FileCheck %s
// CHECK: error: returning while 'q' may still own blocks [weavec-safe:owner-leak]
// CHECK-NOT: WEAVEC_DROPS
// CHECK: note: choice: write 'clear(&q);' before the 'return'
#include <stdlib.h>
#include <weavec.h>
struct node { struct node *WEAVEC_OWNED next; };
struct queue { struct node *WEAVEC_OWNED head; };
void push(struct queue *q, struct node *WEAVEC_OWNED n);
struct node *WEAVEC_OWNED pop(struct queue *q);
void clear(struct queue *WEAVEC_DROPS q);
int main(void) {
  struct queue q = {0};
  push(&q, calloc(1, sizeof(struct node)));
  clear(&q);
  struct node *n = pop(&q);
  free(n);
  return 0;
}
