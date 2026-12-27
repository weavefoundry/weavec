// RFC 0067 amendment 28: threads share a struct that the file only names. The
// link and `weavec check` ask the file that defines it for its lock.
// RUN: rm -rf %t && split-file %s %t && cd %t
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -c main.c -o main.o
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -c queue.c -o queue.o
// RUN: %weavec_cc main.o queue.o -o prog -lpthread
// RUN: ./prog
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec check main.c queue.c -- -std=gnu17
//
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -DNO_LOCK -c queue.c -o bad.o
// RUN: not %weavec_cc main.o bad.o -o prog -lpthread 2>&1 | FileCheck %s
// RUN: env WEAVEC_CACHE_DIR=%t/cache not %weavec check main.c queue.c -- -std=gnu17 -DNO_LOCK 2>&1 | FileCheck %s

// CHECK: 'struct queue' is shared by threads, and is not safe to share [weavec-safe:thread-share]
// CHECK-DAG: note: several threads have one here
// CHECK-DAG: queue.c:{{[0-9:]+}}: note: it has no lock, and members that are not '_Atomic': give it the lock that guards them, or give each thread its own

//--- queue.h
#include <weavec.h>
struct queue;
struct queue *WEAVEC_OWNED queue_new(void);
void queue_put(struct queue *q, int value);
int queue_sum(struct queue *q);
void queue_free(struct queue *WEAVEC_OWNED q);
//--- main.c
#include "queue.h"
#include <pthread.h>
#include <stdlib.h>
struct job {
  struct queue *q;
  int from;
};
static void *work(void *given) {
  const struct job *job = given;
  for (int i = 0; i < 100; i++)
    queue_put(job->q, job->from + i);
  return NULL;
}
int main(void) {
  struct queue *q = queue_new();
  if (!q)
    return 1;
  struct job a = {q, 0};
  struct job b = {q, 100};
  pthread_t one, two;
  if (pthread_create(&one, NULL, work, &a) != 0)
    abort();
  if (pthread_create(&two, NULL, work, &b) != 0)
    abort();
  pthread_join(one, NULL);
  pthread_join(two, NULL);
  int sum = queue_sum(q);
  queue_free(q);
  return sum == 19900 ? 0 : 1;
}
//--- queue.c
#include "queue.h"
#include <pthread.h>
#include <stdlib.h>
#ifdef NO_LOCK
struct queue {
  int sum;
};
struct queue *WEAVEC_OWNED queue_new(void) {
  return calloc(1, sizeof(struct queue));
}
void queue_put(struct queue *q, int value) { q->sum += value; }
int queue_sum(struct queue *q) { return q->sum; }
void queue_free(struct queue *WEAVEC_OWNED q) { free(q); }
#else
struct queue {
  pthread_mutex_t lock;
  int sum;
};
struct queue *WEAVEC_OWNED queue_new(void) {
  struct queue *q = calloc(1, sizeof(struct queue));
  if (q && pthread_mutex_init(&q->lock, NULL) != 0) {
    free(q);
    return NULL;
  }
  return q;
}
void queue_put(struct queue *q, int value) {
  pthread_mutex_lock(&q->lock);
  q->sum += value;
  pthread_mutex_unlock(&q->lock);
}
int queue_sum(struct queue *q) {
  pthread_mutex_lock(&q->lock);
  int sum = q->sum;
  pthread_mutex_unlock(&q->lock);
  return sum;
}
void queue_free(struct queue *WEAVEC_OWNED q) {
  pthread_mutex_destroy(&q->lock);
  free(q);
}
#endif
