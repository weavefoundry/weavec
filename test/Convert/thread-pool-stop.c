// A pool with a function that joins its threads, and one that frees it (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct task { char *name; int size; struct task *next; };
struct pool { pthread_mutex_t lock; pthread_cond_t cond; struct task *head; struct task *tail; bool stop; size_t done; int size_total; pthread_t *threads; size_t nthreads; };
static void *pool_main(void *arg) {
  struct pool *pool = arg;
  for (;;) {
    pthread_mutex_lock(&pool->lock);
    while (pool->head == NULL && !pool->stop) pthread_cond_wait(&pool->cond, &pool->lock);
    struct task *task = pool->head;
    if (task == NULL) { pthread_mutex_unlock(&pool->lock); return NULL; }
    pool->head = task->next;
    task->next = NULL;
    if (pool->head == NULL) pool->tail = NULL;
    pthread_mutex_unlock(&pool->lock);
    int size = (int)strlen(task->name) * task->size;
    free(task->name);
    free(task);
    pthread_mutex_lock(&pool->lock);
    pool->done++;
    pool->size_total += size;
    pthread_mutex_unlock(&pool->lock);
  }
}
static void pool_stop(struct pool *pool) {
  pthread_mutex_lock(&pool->lock);
  pool->stop = true;
  pthread_cond_broadcast(&pool->cond);
  pthread_mutex_unlock(&pool->lock);
  for (size_t i = 0; i < pool->nthreads; i++) pthread_join(pool->threads[i], NULL);
  pool->nthreads = 0;
}
static void pool_destroy(struct pool *pool) {
  if (pool == NULL) return;
  pool_stop(pool);
  while (pool->head != NULL) {
    struct task *next = pool->head->next;
    free(pool->head->name);
    free(pool->head);
    pool->head = next;
  }
  pthread_mutex_destroy(&pool->lock);
  pthread_cond_destroy(&pool->cond);
  free(pool->threads);
  free(pool);
}
static struct pool *pool_create(size_t n) {
  struct pool *pool = calloc(1, sizeof *pool);
  if (pool == NULL) return NULL;
  pool->threads = calloc(n, sizeof *pool->threads);
  if (pool->threads == NULL) { free(pool); return NULL; }
  pthread_mutex_init(&pool->lock, NULL);
  pthread_cond_init(&pool->cond, NULL);
  for (size_t i = 0; i < n; i++) {
    if (pthread_create(&pool->threads[i], NULL, pool_main, pool) != 0) { pool_destroy(pool); return NULL; }
    pool->nthreads++;
  }
  return pool;
}
static bool pool_submit(struct pool *pool, const char *name, int size) {
  struct task *task = malloc(sizeof *task);
  if (task == NULL) return false;
  task->name = strdup(name);
  if (task->name == NULL) { free(task); return false; }
  task->size = size;
  task->next = NULL;
  pthread_mutex_lock(&pool->lock);
  if (pool->tail != NULL) pool->tail->next = task;
  else pool->head = task;
  pool->tail = task;
  pthread_cond_signal(&pool->cond);
  pthread_mutex_unlock(&pool->lock);
  return true;
}
static size_t pool_done(struct pool *pool) {
  pthread_mutex_lock(&pool->lock);
  size_t done = pool->done;
  pthread_mutex_unlock(&pool->lock);
  return done;
}
int main(void) {
  struct pool *pool = pool_create(3);
  if (pool == NULL) return 1;
  for (int i = 0; i < 20; i++) if (!pool_submit(pool, "job", i)) break;
  while (pool_done(pool) < 20) {}
  pool_stop(pool);
  printf("%zu %d\n", pool->done, pool->size_total);
  pool_destroy(pool);
  return 0;
}
