// RUN: %weavec_cc -std=gnu17 -O2 -g -fweavec-safe %s -o %t
// RUN: %t | FileCheck --check-prefix=FINE %s
// RUN: not --crash %t inside 2>&1 | FileCheck --check-prefix=INSIDE %s
// RUN: not --crash %t clear 2>&1 | FileCheck --check-prefix=CLEAR %s
// RUN: not --crash %t number 2>&1 | FileCheck --check-prefix=NUMBER %s
// RUN: not --crash %t break 2>&1 | FileCheck --check-prefix=BREAK %s
// RUN: not --crash %t free 2>&1 | FileCheck --check-prefix=FREE %s
// RUN: %weavec_cc -std=gnu17 -O0 -g -fweavec-safe %s -o %t.0
// RUN: %t.0 | FileCheck --check-prefix=FINE %s
// RUN: not --crash %t.0 free 2>&1 | FileCheck --check-prefix=FREE %s
//
// RFC 0043, amendment 372: the loops that empty an object say that its list is
// null where they end, and the program compares it there. The functions that
// take an element out stop at an odd number, which the callers do not know.

// FINE: drained
// FINE-NEXT: end
// INSIDE: weavec: owner-leak at {{.*}}drained.c:{{[0-9:]+}}: the loop has ended and 's->ready.head' still owns a block
// CLEAR: weavec: owner-leak at {{.*}}drained.c:{{[0-9:]+}}: the loop has ended and 'q->head' still owns a block
// CLEAR: in queue_clear
// NUMBER: weavec: owner-leak at {{.*}}drained.c:{{[0-9:]+}}: the loop has ended and 'q->head' still owns a block
// NUMBER: in by_number
// BREAK: weavec: owner-leak at {{.*}}drained.c:{{[0-9:]+}}: the loop has ended and 'q->head' still owns a block
// BREAK: in by_break
// FREE: weavec: owner-leak at {{.*}}drained.c:{{[0-9:]+}}: the loop has ended and 'q->head' still owns a block
// FREE: in queue_free

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct job { int v; struct job *WEAVEC_OWNED next; } job;
typedef struct queue { size_t n; job *last; job *WEAVEC_OWNED head; } queue;
typedef struct server { int fd; queue ready; queue *late; } server;
job *WEAVEC_OWNED queue_pop_even(queue *q);
__attribute__((noinline)) bool queue_next(queue *q, job *WEAVEC_OWNED_IF(return) *out);
static void queue_free(queue *WEAVEC_OWNED q) {
  job *j;
  while ((j = queue_pop_even(q)) != NULL)
    free(j);
  puts("drained");
  free(q);
}
static void queue_clear(queue *WEAVEC_DROPS q) {
  job *j;
  while (queue_next(q, &j))
    free(j);
}
static void by_number(queue *WEAVEC_DROPS q) {
  while (q->n > 0)
    free(queue_pop_even(q));
}
static void by_break(queue *WEAVEC_DROPS q) {
  for (;;) {
    job *j = queue_pop_even(q);
    if (!j)
      break;
    free(j);
  }
}
static void push(queue *q, int v) {
  job *j = calloc(1, sizeof *j);
  if (!j)
    abort();
  j->v = v;
  j->next = q->head;
  q->head = j;
  q->n++;
}
static void inside(server *WEAVEC_DROPS s) {
  for (job *j = queue_pop_even(&s->ready); j; j = queue_pop_even(&s->ready))
    free(j);
}
int main(int argc, char **argv) {
  const char *which = argc > 1 ? argv[1] : "";
  queue *q = calloc(1, sizeof *q);
  server *s = calloc(1, sizeof *s);
  if (!q || !s)
    abort();
  push(q, 4);
  push(&s->ready, 6);
  if (strcmp(which, "inside") == 0)
    push(&s->ready, 7);
  inside(s);
  free(s);
  if (strcmp(which, "clear") == 0)
    push(q, 3);
  queue_clear(q);
  push(q, 8);
  if (strcmp(which, "number") == 0) {
    push(q, 9);
    q->n = 0;
  }
  by_number(q);
  push(q, 10);
  if (strcmp(which, "break") == 0)
    push(q, 11);
  by_break(q);
  push(q, 12);
  if (strcmp(which, "free") == 0)
    push(q, 13);
  queue_free(q);
  puts("end");
}
WEAVEC_UNSAFE job *WEAVEC_OWNED queue_pop_even(queue *q) {
  job *j = q->head;
  if (!j || j->v % 2)
    return NULL;
  q->head = j->next;
  j->next = NULL;
  q->n--;
  return j;
}
WEAVEC_UNSAFE bool queue_next(queue *q, job *WEAVEC_OWNED_IF(return) *out) {
  *out = queue_pop_even(q);
  return *out != NULL;
}
