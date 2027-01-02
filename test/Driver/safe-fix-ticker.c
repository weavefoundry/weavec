// A heap whose function that puts an element in its place is called for
// each move (RFC 0043, amendment 369), and a member that counts what is
// still to do, which is no count of owners (RFC 0064, amendment 17)
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/clock.c %t/main.c %t/queue.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/queue.c --check-prefix=QUEUE_C
// RUN: FileCheck %s --input-file=%t/queue.h --check-prefix=QUEUE_H
// RUN: %weavec_cc -O1 -fno-weavec %t/clock.c %t/main.c %t/queue.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/clock.c %t/main.c %t/queue.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}1 6{{$}}
// OUT-NEXT: {{^}}1 0{{$}}
// OUT-NEXT: {{^}}1 1{{$}}
// OUT-NEXT: {{^}}8: soon@5 beat@10 odd@12 beat@15 beat@18 beat@21 beat@24 beat@27 {{$}}
// OUT-NEXT: {{^}}1: once@33 {{$}}
// OUT-NEXT: {{^}}9 ran, 1 failed, 1 left at 60{{$}}
// QUEUE_H: int left; /* how often it runs again */
// QUEUE_C: static void put(queue *q, size_t i, job *WEAVEC_OWNED j) {
//--- clock.h
#ifndef CLOCK_H
#define CLOCK_H
#include "queue.h"
struct ticker {
  queue jobs;
  unsigned long now;
  int ran, failed;
};
void ticker_init(struct ticker *t);
bool ticker_every(struct ticker *t, const char *name, unsigned long after,
                  int again, int (*run)(job *, void *));
int ticker_until(struct ticker *t, unsigned long end, void *context);
void ticker_stop(struct ticker *t);
#endif
//--- queue.h
#ifndef QUEUE_H
#define QUEUE_H
#include <stdbool.h>
#include <stddef.h>
/* A queue of jobs by their deadline: a binary heap of pointers. */
typedef struct job {
  unsigned long at;
  unsigned seq;
  char *name;
  int (*run)(struct job *self, void *context);
  int left; /* how often it runs again */
  size_t place;
} job;
typedef struct queue {
  job **heap;
  size_t n, cap;
  unsigned seq;
} queue;
job *job_new(const char *name, unsigned long at, int again,
             int (*run)(job *, void *));
void job_free(job *j);
bool queue_add(queue *q, job *j);
job *queue_pop(queue *q);
const job *queue_peek(const queue *q);
bool queue_cancel(queue *q, const char *name);
bool queue_move(queue *q, const char *name, unsigned long at);
void queue_done(queue *q);
#endif
//--- clock.c
#include "clock.h"
#include <string.h>
void ticker_init(struct ticker *t) { memset(t, 0, sizeof *t); }
bool ticker_every(struct ticker *t, const char *name, unsigned long after,
                  int again, int (*run)(job *, void *)) {
  job *j = job_new(name, t->now + after, again, run);
  if (!j)
    return false;
  if (!queue_add(&t->jobs, j)) {
    job_free(j);
    return false;
  }
  return true;
}
int ticker_until(struct ticker *t, unsigned long end, void *context) {
  int count = 0;
  while (queue_peek(&t->jobs) && queue_peek(&t->jobs)->at <= end) {
    job *j = queue_pop(&t->jobs);
    unsigned long late = j->at - t->now;
    t->now = j->at;
    int status = j->run(j, context);
    t->ran++;
    count++;
    if (status != 0)
      t->failed++;
    if (status == 0 && j->left > 0) {
      j->left--;
      j->at += late ? late : 1;
      if (queue_add(&t->jobs, j))
        continue;
      t->failed++;
    }
    job_free(j);
  }
  if (t->now < end)
    t->now = end;
  return count;
}
void ticker_stop(struct ticker *t) { queue_done(&t->jobs); }
//--- main.c
#include "clock.h"
#include <stdio.h>
#include <string.h>
struct text {
  char all[512];
  size_t n;
};
static int say(job *self, void *context) {
  struct text *t = context;
  int n = snprintf(t->all + t->n, sizeof t->all - t->n, "%s@%lu ", self->name,
                   self->at);
  if (n < 0 || (size_t)n >= sizeof t->all - t->n)
    return 1;
  t->n += (size_t)n;
  return 0;
}
static int fail(job *self, void *context) {
  say(self, context);
  return self->left % 2;
}
int main(void) {
  struct ticker t;
  struct text out = {{0}, 0};
  ticker_init(&t);
  bool ok = ticker_every(&t, "beat", 10, 5, say) &&
            ticker_every(&t, "once", 15, 0, say) &&
            ticker_every(&t, "odd", 12, 3, fail) &&
            ticker_every(&t, "late", 90, 1, say) &&
            ticker_every(&t, "gone", 11, 9, say) &&
            ticker_every(&t, "soon", 70, 0, say);
  printf("%d %zu\n", ok, t.jobs.n);
  printf("%d %d\n", queue_cancel(&t.jobs, "gone"),
         queue_cancel(&t.jobs, "nobody"));
  printf("%d %d\n", queue_move(&t.jobs, "soon", 5),
         queue_move(&t.jobs, "once", 33));
  int first = ticker_until(&t, 30, &out);
  printf("%d: %s\n", first, out.all);
  out.n = 0;
  int second = ticker_until(&t, 60, &out);
  printf("%d: %s\n", second, out.all);
  printf("%d ran, %d failed, %zu left at %lu\n", t.ran, t.failed, t.jobs.n,
         t.now);
  ticker_stop(&t);
  return 0;
}
//--- queue.c
#include "queue.h"
#include <stdlib.h>
#include <string.h>
job *job_new(const char *name, unsigned long at, int again,
             int (*run)(job *, void *)) {
  job *j = calloc(1, sizeof(job));
  if (j == NULL)
    return NULL;
  j->name = strdup(name);
  if (j->name == NULL) {
    free(j);
    return NULL;
  }
  j->at = at;
  j->left = again;
  j->run = run;
  return j;
}
void job_free(job *j) {
  if (j != NULL) {
    free(j->name);
    free(j);
  }
}
static bool before(const job *a, const job *b) {
  return a->at != b->at ? a->at < b->at : a->seq < b->seq;
}
static void put(queue *q, size_t i, job *j) {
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
bool queue_add(queue *q, job *j) {
  if (q->n == q->cap) {
    size_t cap = q->cap ? q->cap * 2 : 4;
    job **heap = realloc(q->heap, cap * sizeof(job *));
    if (heap == NULL)
      return false;
    q->heap = heap;
    q->cap = cap;
  }
  j->seq = q->seq++;
  q->n++;
  put(q, q->n - 1, j);
  up(q, q->n - 1);
  return true;
}
static job *take(queue *q, size_t i) {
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
job *queue_pop(queue *q) { return q->n ? take(q, 0) : NULL; }
const job *queue_peek(const queue *q) { return q->n ? q->heap[0] : NULL; }
static job *find(const queue *q, const char *name) {
  for (size_t i = 0; i < q->n; i++)
    if (strcmp(q->heap[i]->name, name) == 0)
      return q->heap[i];
  return NULL;
}
bool queue_cancel(queue *q, const char *name) {
  job *j = find(q, name);
  if (j == NULL)
    return false;
  job_free(take(q, j->place));
  return true;
}
bool queue_move(queue *q, const char *name, unsigned long at) {
  job *j = find(q, name);
  if (j == NULL)
    return false;
  unsigned long was = j->at;
  j->at = at;
  if (at < was)
    up(q, j->place);
  else
    down(q, j->place);
  return true;
}
void queue_done(queue *q) {
  for (size_t i = 0; i < q->n; i++)
    job_free(q->heap[i]);
  free(q->heap);
  memset(q, 0, sizeof *q);
}
