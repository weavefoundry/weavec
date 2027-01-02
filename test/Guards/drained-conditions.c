// RUN: %weavec_cc -std=gnu17 -O2 -g -fweavec-safe %s -o %t
// RUN: %t | FileCheck --check-prefix=FINE %s
// RUN: not --crash %t 0 2>&1 | FileCheck --check-prefixes=LEFT,F0 %s
// RUN: not --crash %t 1 2>&1 | FileCheck --check-prefixes=LEFT,F1 %s
// RUN: not --crash %t 2 2>&1 | FileCheck --check-prefixes=LEFT,F2 %s
// RUN: not --crash %t 3 2>&1 | FileCheck --check-prefixes=LEFT,F3 %s
// RUN: not --crash %t 4 2>&1 | FileCheck --check-prefixes=LEFT,F4 %s
// RUN: not --crash %t 5 2>&1 | FileCheck --check-prefixes=LEFT,F5 %s
// RUN: not --crash %t 7 2>&1 | FileCheck --check-prefixes=LEFT,F7 %s
//
// RFC 0043, amendment 372: each way to write a loop that empties an object,
// however its condition is read, has the comparison in the code that is made.

// FINE: end
// LEFT: weavec: owner-leak at {{.*}}: the loop has ended and 'q->head' still owns a block
// F0: in f0
// F1: in f1
// F2: in f2
// F3: in f3
// F4: in f4
// F5: in f5
// F7: in f7

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
typedef struct job {
  int v;
  struct job *WEAVEC_OWNED next;
} job;
typedef struct queue {
  size_t n;
  job *last;
  job *WEAVEC_OWNED head;
} queue;
__attribute__((noinline)) job *WEAVEC_OWNED pop(queue *q);
bool queue_empty(const queue *q) { return !q->head || q->head->v % 2; }
static void f0(queue *WEAVEC_OWNED q) {
  job *j;
  while (likely((j = pop(q)) != NULL))
    free(j);
  free(q);
}
static void f1(queue *WEAVEC_OWNED q) {
  for (;;) {
    job *j = pop(q);
    if (unlikely(!j))
      break;
    free(j);
  }
  free(q);
}
static void f2(queue *WEAVEC_OWNED q) {
  while (!queue_empty(q)) {
    job *j = pop(q);
    free(j);
  }
  free(q);
}
static void f3(queue *WEAVEC_OWNED q) {
  while (1) {
    job *j = pop(q);
    if (j == NULL)
      break;
    free(j);
  }
  free(q);
}
static void f4(queue *WEAVEC_OWNED q) {
  for (job *j; (j = pop(q));)
    free(j);
  free(q);
}
static void f5(queue *WEAVEC_OWNED q) {
  job *j = pop(q);
  while (j != NULL) {
    free(j);
    j = pop(q);
  }
  free(q);
}
static void f6(queue *WEAVEC_OWNED q) {
  bool more = true;
  while (more) {
    job *j = pop(q);
    more = j != NULL;
    free(j);
  }
  if (q->head)
    abort();
  free(q);
}
static void f7(queue *WEAVEC_OWNED q) {
  do {
  } while (0);
  while (!(queue_empty(q)))
    free(pop(q));
  free(q);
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
int main(int argc, char **argv) {
  static void (*const all[])(queue *WEAVEC_OWNED q) = {f0, f1, f2, f3,
                                                       f4, f5, f6, f7};
  for (int i = 0; i < 8; i++) {
    queue *q = calloc(1, sizeof *q);
    if (!q)
      abort();
    push(q, 2);
    push(q, 4);
    if (argc > 1 && atoi(argv[1]) == i)
      push(q, 5);
    all[i](q);
  }
  puts("end");
}
WEAVEC_UNSAFE job *WEAVEC_OWNED pop(queue *q) {
  job *j = q->head;
  if (!j || j->v % 2)
    return NULL;
  q->head = j->next;
  j->next = NULL;
  q->n--;
  return j;
}
