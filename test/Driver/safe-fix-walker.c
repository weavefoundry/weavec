// RFC 0061 amendment 66: a parameter that goes on as a cursor after its block
// was stored gets a second name, and no link is cut.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c
// RUN: %weavec_cc -O2 -fweavec-safe %t/f.c -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O2 %s -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}4 nodes, sum 10, last 4{{$}}
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  int n;
};
struct queue {
  struct node *WEAVEC_OWNED head;
  struct node *tail;
  int count, sum;
};

// CHECK-LABEL: void append(
void append(struct queue *q, struct node *WEAVEC_OWNED p) {
  // CHECK: struct node *last = p;
  // CHECK-NEXT: if (q->tail)
  if (q->tail)
    q->tail->next = p;
  else
    q->head = p;
  // CHECK: while (last->next)
  // CHECK-NEXT: last = last->next;
  // CHECK-NEXT: q->tail = last;
  while (p->next)
    p = p->next;
  q->tail = p;
}

// CHECK-LABEL: void count(
void count(struct queue *q, struct node *WEAVEC_OWNED p) {
  // CHECK: struct node *last = p;
  if (q->tail)
    q->tail->next = p;
  else
    q->head = p;
  q->tail = p;
  // CHECK: for (; last != NULL; last = last->next) {
  for (; p != NULL; p = p->next) {
    q->count++;
    q->sum += p->n;
  }
}

static struct node *WEAVEC_OWNED make(int n, struct node *WEAVEC_OWNED next) {
  struct node *made = calloc(1, sizeof *made);
  if (made == NULL)
    abort();
  made->n = n;
  made->next = next;
  return made;
}

int main(void) {
  struct queue q = {0};
  append(&q, make(1, make(2, NULL)));
  append(&q, make(3, NULL));
  count(&q, make(4, NULL));
  int nodes = 0;
  int sum = 0;
  for (struct node *n = q.head; n != NULL; n = n->next) {
    nodes++;
    sum += n->n;
  }
  printf("%d nodes, sum %d, last %d\n", nodes, sum, q.tail->n);
  while (q.head) {
    struct node *next = q.head->next;
    q.head->next = NULL;
    free(q.head);
    q.head = next;
  }
  return 0;
}
