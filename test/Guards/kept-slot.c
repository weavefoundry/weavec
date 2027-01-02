// A queue that forgets to move its tail back: the store through it reaches the
// block that was released, and no other object (RFC 0043, amendment 148; RFC
// 0058). The checked build reports it. A last link that is not null is
// 'owner-leak'.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: not --crash %t twice 2>&1 | FileCheck %s --check-prefix=TWICE
// RUN: %weavec_cc -O1 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: not --crash %t.full 2>&1 | FileCheck %s --check-prefix=FULL
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct job {
  int id;
  struct job *WEAVEC_OWNED next;
};
struct queue {
  struct job *WEAVEC_OWNED head;
  struct job *WEAVEC_OWNED *tail;
};

__attribute__((noinline)) static void push(struct queue *q, int id) {
  struct job *job = calloc(1, sizeof *job);
  if (job == NULL)
    abort();
  job->id = id;
  // TWICE: weavec: owner-leak at {{.*}}kept-slot.c:[[#@LINE+2]]{{.*}}: '*q->tail' is assigned over while it owns a block
  // FULL: weavec: heap-use-after-free at {{.*}}kept-slot.c:[[#@LINE+1]]
  *q->tail = job;
  q->tail = &job->next;
}

__attribute__((noinline)) static int pop(struct queue *q) {
  struct job *job = q->head;
  if (job == NULL)
    return -1;
  q->head = job->next;
  const int id = job->id;
  free(job);
  return id;
}

int main(int argc, char **argv) {
  (void)argv;
  struct queue q = {0};
  q.tail = &q.head;
  push(&q, 1);
  if (argc > 1) {
    q.tail = &q.head;
    push(&q, 2);
  }
  // CHECK: 1
  printf("%d\n", pop(&q));
  struct job *others[100];
  for (int i = 0; i < 100; i++) {
    others[i] = calloc(1, sizeof *others[i]);
    if (others[i] == NULL)
      abort();
  }
  push(&q, 3);
  int changed = 0;
  for (int i = 0; i < 100; i++) {
    changed += others[i]->next != NULL;
    free(others[i]->next);
    others[i]->next = NULL;
    free(others[i]);
    others[i] = NULL;
  }
  // CHECK-NEXT: 0 -1
  printf("%d %d\n", changed, pop(&q));
  while (q.head != NULL)
    pop(&q);
  return 0;
}
