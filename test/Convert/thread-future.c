// An object with a count of its owners under its lock (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
struct future { pthread_mutex_t lock; pthread_cond_t ready; bool done; int value; unsigned refs; };
struct request { struct future *future; int n; };
static struct future *future_new(void) {
  struct future *f = calloc(1, sizeof *f);
  if (f == NULL) return NULL;
  pthread_mutex_init(&f->lock, NULL);
  pthread_cond_init(&f->ready, NULL);
  f->refs = 1;
  return f;
}
static struct future *future_get(struct future *f) {
  pthread_mutex_lock(&f->lock); f->refs++; pthread_mutex_unlock(&f->lock);
  return f;
}
static void future_put(struct future *f) {
  pthread_mutex_lock(&f->lock);
  bool last = --f->refs == 0;
  pthread_mutex_unlock(&f->lock);
  if (last) { pthread_mutex_destroy(&f->lock); pthread_cond_destroy(&f->ready); free(f); }
}
static void future_set(struct future *f, int value) {
  pthread_mutex_lock(&f->lock);
  f->value = value; f->done = true;
  pthread_cond_broadcast(&f->ready);
  pthread_mutex_unlock(&f->lock);
}
static int future_wait(struct future *f) {
  pthread_mutex_lock(&f->lock);
  while (!f->done) pthread_cond_wait(&f->ready, &f->lock);
  int value = f->value;
  pthread_mutex_unlock(&f->lock);
  return value;
}
static void *run(void *arg) {
  struct request *r = arg;
  int a = 0, b = 1;
  for (int i = 0; i < r->n; i++) { int c = a + b; a = b; b = c; }
  future_set(r->future, a);
  future_put(r->future);
  free(r);
  return NULL;
}
static struct future *submit(int n) {
  struct future *f = future_new();
  if (f == NULL) return NULL;
  struct request *r = malloc(sizeof *r);
  if (r == NULL) { future_put(f); return NULL; }
  r->future = future_get(f); r->n = n;
  pthread_t t;
  if (pthread_create(&t, NULL, run, r) != 0) { future_put(r->future); free(r); future_put(f); return NULL; }
  pthread_detach(t);
  return f;
}
int main(void) {
  struct future *f = submit(20);
  if (f == NULL) return 1;
  printf("%d\n", future_wait(f));
  future_put(f);
  return 0;
}
