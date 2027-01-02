// RFC 0043 amendment 369: a call of a function that only stores an element
// (`put(q, i, j);`) is read as the store, where ownership's rules need to
// know which element is there twice
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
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
// expected-error@+1 {{'q->heap[k]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
void twice(queue *q, size_t i, size_t k) { put(q, i, q->heap[k]); }
void lost_hole(queue *q, size_t i) {
// expected-error@+1 {{'q->heap[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  job *j = q->heap[i];
  while (i > 0) {
    size_t parent = (i - 1) / 2;
// expected-error@+1 {{'q->heap[parent]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    put(q, i, q->heap[parent]);
    i = parent;
  }
  jf(j);
}
void wrong_step(queue *q, size_t i) {
// expected-error@+1 {{'q->heap[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  job *j = q->heap[i];
  while (i > 1) {
    size_t parent = (i - 1) / 2;
// expected-error@+1 {{'q->heap[parent]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    put(q, i, q->heap[parent]);
    i = parent - 1;
  }
  put(q, i, j);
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
