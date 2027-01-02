// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0067, amendment 32: a `void *` argument under the name of its struct.
#include <pthread.h>
#include <stddef.h>
#include <weavec.h>
struct task { struct task *WEAVEC_OWNED next; int n; };
struct pool { pthread_mutex_t lock; struct task *WEAVEC_OWNED head; struct task *WEAVEC_OWNED done; };
// `arg` is the pool that `pool` names: what was taken out under its lock is put
// back under it, after it was given up for a while.
void *run_one(void *arg) {
  struct pool *pool = arg;
  pthread_mutex_lock(&pool->lock);
  struct task *task = pool->head;
  if (task) {
    pool->head = task->next;
    pthread_mutex_unlock(&pool->lock);
    task->n++;
    pthread_mutex_lock(&pool->lock);
    task->next = pool->done;
    pool->done = task;
  }
  pthread_mutex_unlock(&pool->lock);
  return NULL;
}

void *run_all(void *arg) {
  struct pool *pool = arg;
  pthread_mutex_lock(&pool->lock);
  for (;;) {
    struct task *task = pool->head;
    if (!task) break;
    pool->head = task->next;
    task->next = pool->done;
    pool->done = task;
  }
  pthread_mutex_unlock(&pool->lock);
  return NULL;
}

// (Lost: it was taken out, and is not put back.)
void *drop_one(void *arg) {
  struct pool *pool = arg;
  pthread_mutex_lock(&pool->lock);
  struct task *task = pool->head;
  if (task) {
// expected-error@+1 {{'arg->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    pool->head = task->next;
    pthread_mutex_unlock(&pool->lock);
// expected-error@+1 {{'task' points into what 'arg->head' owned before it was replaced [weavec-safe:stale-borrow]}}
    task->n++;
    pthread_mutex_lock(&pool->lock);
  }
  pthread_mutex_unlock(&pool->lock);
  return NULL;
}
