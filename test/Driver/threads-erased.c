// RFC 0067 amendment 30: a pool in another file takes its jobs as a `void *`
// that owns: what a job points to is asked where it is given.
// RUN: rm -rf %t && split-file %s %t && cd %t
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -c pool.c -o pool.o
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -c bad.c -o bad.o
// RUN: not %weavec_cc bad.o pool.o -pthread -o bad 2>&1 | FileCheck --match-full-lines bad.c
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe good.c pool.c -pthread -o good
// RUN: ./good | FileCheck good.c
// RUN: not %weavec_cc -std=gnu17 -O1 -fweavec-safe one.c -pthread -o one 2>&1 | FileCheck one.c
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe list.c -o list

//--- pool.h
#include <weavec.h>
struct pool;
struct pool *WEAVEC_OWNED pool_new(void);
void pool_submit(struct pool *pool, void (*run)(void *job),
                 void *WEAVEC_OWNED job);
void pool_free(struct pool *WEAVEC_OWNED pool);

//--- pool.c
#include "pool.h"
#include <pthread.h>
#include <stdlib.h>
struct task {
  struct task *WEAVEC_OWNED next;
  void (*run)(void *job);
  void *WEAVEC_OWNED job;
};
struct pool {
  pthread_mutex_t lock;
  pthread_cond_t work;
  struct task *WEAVEC_OWNED head;
  int stopping;
  pthread_t thread;
};
static void *worker(void *arg) {
  struct pool *pool = arg;
  pthread_mutex_lock(&pool->lock);
  for (;;) {
    while (!pool->head && !pool->stopping)
      pthread_cond_wait(&pool->work, &pool->lock);
    struct task *task = pool->head;
    if (!task)
      break;
    pool->head = task->next;
    pthread_mutex_unlock(&pool->lock);
    task->run(task->job);
    free(task->job);
    free(task);
    pthread_mutex_lock(&pool->lock);
  }
  pthread_mutex_unlock(&pool->lock);
  return NULL;
}
struct pool *pool_new(void) {
  struct pool *pool = calloc(1, sizeof *pool);
  if (!pool)
    abort();
  pthread_mutex_init(&pool->lock, NULL);
  pthread_cond_init(&pool->work, NULL);
  if (pthread_create(&pool->thread, NULL, worker, pool) != 0)
    abort();
  return pool;
}
static struct task *WEAVEC_OWNED task_new(void (*run)(void *job),
                                          void *WEAVEC_OWNED job) {
  struct task *task = calloc(1, sizeof *task);
  if (!task)
    abort();
  task->run = run;
  task->job = job;
  return task;
}
void pool_submit(struct pool *pool, void (*run)(void *job), void *job) {
  struct task *task = task_new(run, job);
  pthread_mutex_lock(&pool->lock);
  task->next = pool->head;
  pool->head = task;
  pthread_cond_signal(&pool->work);
  pthread_mutex_unlock(&pool->lock);
}
void pool_free(struct pool *pool) {
  pthread_mutex_lock(&pool->lock);
  pool->stopping = 1;
  pthread_cond_signal(&pool->work);
  pthread_mutex_unlock(&pool->lock);
  pthread_join(pool->thread, NULL);
  if (pool->head)
    abort();
  pthread_mutex_destroy(&pool->lock);
  pthread_cond_destroy(&pool->work);
  free(pool);
}

//--- bad.c
#include "pool.h"
#include <stdio.h>
#include <stdlib.h>
struct job {
  long *total;
};
static void add(void *arg) {
  struct job *job = arg;
  *job->total += 1;
}
int main(void) {
  long *total = calloc(1, sizeof *total);
  struct pool *pool = pool_new();
  struct job *job = malloc(sizeof *job);
  if (!job || !total)
    abort();
  job->total = total;
  pool_submit(pool, add, job);
  *total += 1;
  pool_free(pool);
  printf("%ld\n", *total);
  free(total);
}
// CHECK: bad.o: error: a thread cannot have 'total' in a 'struct job' that another may take: this thread may go on using what that 'long *' points to [weavec-safe:thread-send]
// CHECK-NEXT: bad.c:18:26: note: it is given here, as a 'void *'
// CHECK-NEXT: pool.c:7:22: note: a thread takes it from 'job' in what 'lock' of 'struct pool' guards
// CHECK-NEXT: bad.c:5:9: note: give it a buffer of its own ('WEAVEC_OWNED'), which this thread copies when it has the block back, or make it a pointer to 'const'

//--- good.c
#include "pool.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
struct total {
  pthread_mutex_t lock;
  long value;
};
struct job {
  struct total *total;
  const char *name;
  int count;
};
static void add(void *arg) {
  struct job *job = arg;
  pthread_mutex_lock(&job->total->lock);
  job->total->value += job->count;
  pthread_mutex_unlock(&job->total->lock);
}
int main(void) {
  static struct total total = {.lock = PTHREAD_MUTEX_INITIALIZER};
  struct pool *pool = pool_new();
  for (int i = 0; i < 10; i++) {
    struct job *job = malloc(sizeof *job);
    if (!job)
      abort();
    *job = (struct job){.total = &total, .name = "one", .count = i};
    pool_submit(pool, add, job);
  }
  pool_free(pool);
  pthread_mutex_lock(&total.lock);
  printf("%ld\n", total.value); // CHECK: 45
  pthread_mutex_unlock(&total.lock);
}

//--- one.c
#include "pool.c"
struct words {
  int *count;
};
static void run(void *arg) {
  struct words *words = arg;
  ++*words->count;
}
int main(void) {
  int *count = calloc(1, sizeof *count);
  struct words *words = malloc(sizeof *words);
  if (!words || !count)
    abort();
  words->count = count;
  void *job = words;
  struct pool *pool = pool_new();
  pool_submit(pool, run, job);
  pool_free(pool);
  free(count);
}
// CHECK: error: a thread cannot have 'count' in a 'struct words'

//--- list.c
#include <stdlib.h>
#include <weavec.h>
// No thread takes what a list of the program holds.
struct node {
  struct node *WEAVEC_OWNED next;
  void *WEAVEC_OWNED value;
};
struct view {
  int *at;
};
static void push(struct node *WEAVEC_OWNED *list, void *WEAVEC_OWNED value) {
  struct node *node = malloc(sizeof *node);
  if (!node)
    abort();
  node->value = value;
  node->next = *list;
  *list = node;
}
int main(void) {
  int *count = calloc(1, sizeof *count);
  struct view *view = malloc(sizeof *view);
  if (!view || !count)
    abort();
  view->at = count;
  struct node *list = NULL;
  push(&list, view);
  while (list) {
    struct node *next = list->next;
    free(list->value);
    free(list);
    list = next;
  }
  free(count);
}
