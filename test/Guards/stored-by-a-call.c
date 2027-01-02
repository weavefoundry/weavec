// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -fweavec-checks=verify %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
//
// RFC 0043, amendment 369: the moves of a heap whose elements know their
// places, each by a call of a function that stores one.

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct job {
  int at;
  size_t place;
  char *WEAVEC_OWNED name;
} job;
typedef struct queue {
  job * WEAVEC_OWNED * WEAVEC_OWNED heap;
  size_t n, cap;
} queue;
typedef struct ticker {
  queue jobs;
} ticker;
static bool before(const job *a, const job *b) { return a->at < b->at; }
static void put(queue *q, size_t i, job *WEAVEC_OWNED j) {
  q->heap[i] = j;
  j->place = i;
}
static void up(queue *q, size_t i) {
  job *j = q->heap[i];
  while (i > 0) {
    size_t parent = (i - 1) / 2;
    if (!before(j, q->heap[parent]))
      break;
    put(q, i, q->heap[parent]);
    i = parent;
  }
  put(q, i, j);
}
static void down(queue *q, size_t i) {
  job *j = q->heap[i];
  for (;;) {
    size_t child = 2 * i + 1;
    if (child >= q->n)
      break;
    if (child + 1 < q->n && before(q->heap[child + 1], q->heap[child]))
      child++;
    if (!before(q->heap[child], j))
      break;
    put(q, i, q->heap[child]);
    i = child;
  }
  put(q, i, j);
}
static job *WEAVEC_OWNED take(queue *q, size_t i) {
  job *j = q->heap[i];
  q->n--;
  if (i != q->n) {
    put(q, i, q->heap[q->n]);
    if (i > 0 && before(q->heap[i], q->heap[(i - 1) / 2]))
      up(q, i);
    else
      down(q, i);
  }
  return j;
}
job *WEAVEC_OWNED pop(queue *q) { return q->n ? take(q, 0) : NULL; }
static void jf(job *WEAVEC_OWNED j) {
  free(j->name);
  free(j);
}
void cancel(queue *q, job *WEAVEC_ESCAPES j) { jf(take(q, j->place)); }
bool add(queue *q, job *WEAVEC_OWNED j) {
  if (q->n == q->cap)
    abort();
  q->n++;
  put(q, q->n - 1, j);
  up(q, q->n - 1);
  return true;
}
void swap(ticker *t, size_t a, size_t b) {
  job *x = t->jobs.heap[a];
  put(&t->jobs, a, t->jobs.heap[b]);
  put(&t->jobs, b, x);
}
job *WEAVEC_OWNED last(queue *q) {
  job *x = q->heap[0];
  job *l = q->heap[--q->n];
  if (q->n) {
    put(q, 0, l);
    down(q, 0);
  }
  return x;
}

static job *WEAVEC_OWNED make(int at, const char *name) {
  job *j = calloc(1, sizeof *j);
  if (!j || !(j->name = strdup(name)))
    abort();
  j->at = at;
  return j;
}
int main(void) {
  ticker t = {0};
  t.jobs.cap = 40;
  t.jobs.heap = calloc(t.jobs.cap, sizeof *t.jobs.heap);
  if (!t.jobs.heap)
    return 1;
  for (int i = 0; i < 40; i++) {
    char name[8];
    snprintf(name, sizeof name, "j%d", i * 7 % 40);
    add(&t.jobs, make(i * 7 % 40, name));
  }
  for (size_t i = 0; i < 12; i++)
    cancel(&t.jobs, t.jobs.heap[i * 5 % t.jobs.n]);
  add(&t.jobs, make(3, "late"));
  bool placed = true;
  for (size_t i = 0; i < t.jobs.n; i++)
    placed = placed && t.jobs.heap[i]->place == i;
  printf("%zu %d:", t.jobs.n, placed);
  job *l = last(&t.jobs);
  printf(" %s", l->name);
  jf(l);
  while (t.jobs.n) {
    job *j = pop(&t.jobs);
    printf(" %s", j->name);
    jf(j);
  }
  printf("\n");
  free(t.jobs.heap);
  return 0;
}

// CHECK: 29 1: j1 j3 late j5 j6 j8 j9 j10 j12 j13 j14 j15 j16 j17 j19 j20 j24 j25 j26 j28 j29 j30 j31 j32 j33 j34 j36 j37 j38
