// A pool of threads that take jobs from a list (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
struct job {
  struct job *next;
  int value;
};
struct pool {
  pthread_mutex_t lock;
  pthread_cond_t ready;
  struct job *jobs;
  bool closed;
  long total;
  pthread_t threads[4];
  int started;
};
static struct job *pool_take(struct pool *p) {
  pthread_mutex_lock(&p->lock);
  while (p->jobs == NULL && !p->closed)
    pthread_cond_wait(&p->ready, &p->lock);
  struct job *j = p->jobs;
  if (j != NULL) {
    p->jobs = j->next;
    j->next = NULL;
  }
  pthread_mutex_unlock(&p->lock);
  return j;
}
static void *work(void *arg) {
  struct pool *p = arg;
  struct job *j;
  while ((j = pool_take(p)) != NULL) {
    pthread_mutex_lock(&p->lock);
    p->total += j->value;
    pthread_mutex_unlock(&p->lock);
    free(j);
  }
  return NULL;
}
static void pool_close(struct pool *p) {
  pthread_mutex_lock(&p->lock);
  p->closed = true;
  pthread_cond_broadcast(&p->ready);
  pthread_mutex_unlock(&p->lock);
}
static void pool_free(struct pool *p) {
  if (p == NULL)
    return;
  pool_close(p);
  for (int i = 0; i < p->started; i++)
    pthread_join(p->threads[i], NULL);
  struct job *j = p->jobs;
  p->jobs = NULL;
  while (j != NULL) {
    struct job *next = j->next;
    free(j);
    j = next;
  }
  pthread_cond_destroy(&p->ready);
  pthread_mutex_destroy(&p->lock);
  free(p);
}
static struct pool *pool_new(void) {
  struct pool *p = calloc(1, sizeof *p);
  if (p == NULL)
    return NULL;
  if (pthread_mutex_init(&p->lock, NULL) != 0) {
    free(p);
    return NULL;
  }
  if (pthread_cond_init(&p->ready, NULL) != 0) {
    pthread_mutex_destroy(&p->lock);
    free(p);
    return NULL;
  }
  for (int i = 0; i < 4; i++) {
    if (pthread_create(&p->threads[i], NULL, work, p) != 0) {
      pool_free(p);
      return NULL;
    }
    p->started++;
  }
  return p;
}
static bool pool_add(struct pool *p, int value) {
  struct job *j = calloc(1, sizeof *j);
  if (j == NULL)
    return false;
  j->value = value;
  pthread_mutex_lock(&p->lock);
  j->next = p->jobs;
  p->jobs = j;
  pthread_cond_signal(&p->ready);
  pthread_mutex_unlock(&p->lock);
  return true;
}
static long pool_total(struct pool *p) {
  pthread_mutex_lock(&p->lock);
  long total = p->total;
  pthread_mutex_unlock(&p->lock);
  return total;
}
int main(void) {
  struct pool *p = pool_new();
  if (p == NULL)
    return 1;
  for (int i = 0; i < 100; i++)
    if (!pool_add(p, i))
      break;
  while (pool_total(p) < 4950) {
  }
  printf("%ld\n", pool_total(p));
  pool_free(p);
  return 0;
}
