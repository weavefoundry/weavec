// RFC 0043 amendment 372: a loop that takes elements out of an object until
// there are none leaves its list empty, which the program compares where the
// loop ends.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
typedef struct job {
  int v;
  struct job *WEAVEC_OWNED next;
} job;
typedef struct queue {
  job *WEAVEC_OWNED head;
  job *tail;
  size_t n;
} queue;
job *WEAVEC_OWNED other_pop(queue *q);
job *WEAVEC_OWNED other_take(queue *q, size_t at);
void job_free(job *WEAVEC_OWNED j);
static job *WEAVEC_OWNED pop(queue *q) {
  job *j = q->head;
  if (j) {
    q->head = j->next;
    j->next = NULL;
    if (!q->head)
      q->tail = NULL;
  }
  return j;
}
static job *at(queue *q, size_t i) {
  if (i >= q->n)
    return NULL;
  job *j = q->head;
  while (i-- > 0)
    j = j->next;
  return j;
}
static job *WEAVEC_OWNED take(queue *q, size_t i) {
  job *j = at(q, i);
  if (!j)
    return NULL;
  q->head = j->next;
  j->next = NULL;
  q->n--;
  return j;
}
void d1(queue *WEAVEC_DROPS q) {
  job *j;
  while ((j = pop(q)))
    job_free(j);
}
void d2(queue *WEAVEC_DROPS q) {
  job *j;
  while ((j = other_pop(q)))
    job_free(j);
}
void d3(queue *WEAVEC_DROPS q) {
  job *j;
  while ((j = take(q, 0)))
    job_free(j);
}
void d4(queue *WEAVEC_DROPS q) {
  job *j;
  while ((j = other_take(q, 0)) != NULL)
    job_free(j);
}
void d5(queue *WEAVEC_DROPS q) {
  for (job *j = other_pop(q); j; j = other_pop(q))
    job_free(j);
}
void d6(queue *WEAVEC_DROPS q) {
  while (q->head)
    job_free(other_pop(q));
}
void d7(queue *WEAVEC_DROPS q) {
  while (q->n)
    job_free(other_pop(q));
}
void d8(queue *WEAVEC_OWNED q) {
  job *j;
  while ((j = other_pop(q)))
    job_free(j);
  free(q);
}
void d9(void) {
  queue q = {0};
  job *j;
  while ((j = other_pop(&q)))
    job_free(j);
}
// expected-error@+1 {{returning while 'q->head' may still own its block, and 'q' is WEAVEC_DROPS [weavec-safe:owner-leak]}}
void e1(queue *WEAVEC_DROPS q) { job_free(other_pop(q)); }
// expected-error@+1 {{returning while 'q->head' may still own its block, and 'q' is WEAVEC_DROPS [weavec-safe:owner-leak]}}
void e2(queue *WEAVEC_DROPS q) { q->n = 0; }
typedef struct named {
  job *WEAVEC_OWNED head;
  job *tail;
  size_t n;
  int lock;
  char *WEAVEC_OWNED name;
} named;
typedef struct server {
  named ready;
  named *WEAVEC_OWNED late;
  int fd;
} server;
bool other_next(named *q, job *WEAVEC_OWNED_IF(return) * out);
int other_get(named *q, job *WEAVEC_OWNED_IF(return == 0) * out);
bool queue_empty(const named *q);
job *WEAVEC_OWNED named_pop(named *q);
void lock_done(int *lock);
void say(const char *text);
void a1(named *WEAVEC_DROPS q) {
  job *j;
  while ((j = named_pop(q)) != NULL)
    job_free(j);
  free(q->name);
  q->name = NULL;
}
void a2(named *WEAVEC_DROPS q) {
  job *j;
  while (other_next(q, &j))
    job_free(j);
  free(q->name);
  q->name = NULL;
}
void a3(named *WEAVEC_DROPS q) {
  job *j;
  while (other_get(q, &j) == 0)
    job_free(j);
  free(q->name);
  q->name = NULL;
}
void a4(named *WEAVEC_DROPS q) {
  while (!queue_empty(q))
    job_free(named_pop(q));
  free(q->name);
  q->name = NULL;
}
void a5(named *WEAVEC_DROPS q) {
  for (;;) {
    job *j = named_pop(q);
    if (!j)
      break;
    job_free(j);
  }
  free(q->name);
  q->name = NULL;
}
void a6(named *WEAVEC_DROPS q) {
  while (q->n > 0) {
    job *j = named_pop(q);
    job_free(j);
  }
  free(q->name);
  q->name = NULL;
}
void a7(named *WEAVEC_OWNED q) {
  if (!q)
    return;
  job *j = named_pop(q);
  while (j) {
    job_free(j);
    j = named_pop(q);
  }
  lock_done(&q->lock);
  free(q->name);
  free(q);
}
void a8(server *WEAVEC_DROPS s) {
  job *j;
  while ((j = named_pop(&s->ready)))
    job_free(j);
  free(s->ready.name);
  s->ready.name = NULL;
  if (s->late) {
    while ((j = named_pop(s->late)))
      job_free(j);
    free(s->late->name);
    free(s->late);
    s->late = NULL;
  }
}
void a9(void) {
  named q = {0};
  for (job *j = named_pop(&q); j != NULL; j = named_pop(&q))
    job_free(j);
  free(q.name);
  say("done");
}
void b1(named *WEAVEC_OWNED q, bool keep) {
  job *j;
  while ((j = named_pop(q)))
    job_free(j);
  free(q->name);
  q->name = NULL;
  if (keep) {
    q->n = 1;
    say("x");
  }
  free(q);
}
void f1(named *WEAVEC_DROPS q) {
  job *j = named_pop(q);
  job_free(j);
  free(q->name);
  q->name = NULL;
// expected-error@+1 {{returning while 'q->head' may still own its block, and 'q' is WEAVEC_DROPS [weavec-safe:owner-leak]}}
}
void f2(named *WEAVEC_DROPS q, int k) {
  job *j;
  while ((j = named_pop(q))) {
    bool last = j->v == k;
    job_free(j);
    if (last)
      break;
  }
  free(q->name);
  q->name = NULL;
// expected-error@+1 {{returning while 'q->head' may still own its block, and 'q' is WEAVEC_DROPS [weavec-safe:owner-leak]}}
}
void f4(named *WEAVEC_DROPS q) {
  while (q->n)
    q->n--;
  free(q->name);
  q->name = NULL;
// expected-error@+1 {{returning while 'q->head' may still own its block, and 'q' is WEAVEC_DROPS [weavec-safe:owner-leak]}}
}
bool queue_next(queue *q, job *WEAVEC_OWNED_IF(return) * out);
void g1(queue *q) {
  job *j;
  while (queue_next(q, &j))
    free(j);
}
void g2(queue *q) {
  job *j = NULL;
  if (queue_next(q, &j))
    free(j);
}
void g3(queue *q) {
  job *j = NULL;
  if (!queue_next(q, &j))
    return;
  j->v = 1;
  free(j);
}
void h1(queue *q, job *WEAVEC_OWNED k) {
  job *j = NULL;
  if (!queue_next(q, &j)) {
    free(k);
    return;
  }
  j->next = k;
// expected-error@+1 {{'j->next' may still own its block when 'j' is released [weavec-safe:owner-leak]}}
  free(j);
}
void h2(queue *q) {
  job *j = NULL;
  if (!queue_next(q, &j))
    return;
  j->next = calloc(1, sizeof *j);
// expected-error@+1 {{'j->next' may still own its block when 'j' is released [weavec-safe:owner-leak]}}
  free(j);
}
