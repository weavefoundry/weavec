// RFC 0061 amendment 2: a queue that asks its tail, or its count, whether it
// is empty. The rules do not know that the head is null then; the fix asks
// the head. (Where the other branch stores the same block after the tail, the
// program tests it: RFC 0043, amendment 153, ownership-last-node.c.)
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/queue.c
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %t/queue.c 2>&1 | FileCheck %s --check-prefix=NOTE
// RUN: cd %t && %weavec fix queue.c -- | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/queue.c
// RUN: cd %t && %weavec check queue.c -- | FileCheck %s --check-prefix=CLEAN
// FIX: 0 after
// CLEAN: no errors
#include <stdlib.h>
#include <weavec.h>

struct msg {
  int id;
  struct msg *WEAVEC_OWNED next;
};
struct queue {
  struct msg *WEAVEC_OWNED head;
  struct msg *tail;
  size_t count;
};

static void after(struct msg *at, struct msg *WEAVEC_OWNED m) { at->next = m; }

void by_tail(struct queue *q, struct msg *WEAVEC_OWNED m) {
  // NOTE: error: 'q->head' is assigned over while it may still own its block [weavec-safe:owner-leak]
  // NOTE: note: fix (likely): test the owner: write 'q->head' for 'q->tail'
  // FIXED: if (q->head)
  if (q->tail)
    after(q->tail, m);
  else
    q->head = m;
  q->tail = m;
}

void by_null(struct queue *q, struct msg *WEAVEC_OWNED m) {
  // NOTE: note: fix (likely): test the owner: write 'q->head' for 'q->tail'
  // FIXED: if (q->head == NULL) {
  if (q->tail == NULL) {
    q->head = m;
    q->tail = m;
  } else {
    after(q->tail, m);
    q->tail = m;
  }
}

void by_count(struct queue *q, struct msg *WEAVEC_OWNED m) {
  // NOTE: note: fix (likely): test the owner: write 'q->head != NULL' for 'q->count > 0'
  // FIXED: if (q->head != NULL)
  if (q->count > 0)
    after(q->tail, m);
  else
    q->head = m;
  q->tail = m;
  q->count++;
}

void by_not_count(struct queue *q, struct msg *WEAVEC_OWNED m) {
  // NOTE: note: fix (likely): test the owner: write 'q->head == NULL' for '!q->count'
  // FIXED: if (q->head == NULL)
  if (!q->count)
    q->head = m;
  else
    after(q->tail, m);
  q->tail = m;
  q->count++;
}

int main(void) {
  struct queue q = {0};
  for (int i = 0; i < 8; i++) {
    struct msg *m = malloc(sizeof *m);
    if (!m)
      break;
    m->id = i;
    m->next = NULL;
    if (i % 4 == 0)
      by_tail(&q, m);
    else if (i % 4 == 1)
      by_null(&q, m);
    else if (i % 4 == 2)
      by_count(&q, m);
    else
      by_not_count(&q, m);
  }
  int sum = 0;
  while (q.head) {
    struct msg *m = q.head;
    q.head = m->next;
    sum += m->id;
    free(m);
  }
  return sum != 28;
}
