// A ring that two threads share (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#define CAP 8
struct ring { pthread_mutex_t m; pthread_cond_t not_full, not_empty; int buf[CAP]; int head, tail, count; int closed; };
static struct ring ring = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, {0}, 0, 0, 0, 0 };
static void ring_put(struct ring *r, int v) {
  pthread_mutex_lock(&r->m);
  while (r->count == CAP) pthread_cond_wait(&r->not_full, &r->m);
  r->buf[r->tail] = v; r->tail = (r->tail + 1) % CAP; r->count++;
  pthread_cond_signal(&r->not_empty);
  pthread_mutex_unlock(&r->m);
}
static int ring_get(struct ring *r, int *out) {
  pthread_mutex_lock(&r->m);
  while (r->count == 0 && !r->closed) pthread_cond_wait(&r->not_empty, &r->m);
  if (r->count == 0) { pthread_mutex_unlock(&r->m); return 0; }
  *out = r->buf[r->head]; r->head = (r->head + 1) % CAP; r->count--;
  pthread_cond_signal(&r->not_full);
  pthread_mutex_unlock(&r->m);
  return 1;
}
static void ring_close(struct ring *r) { pthread_mutex_lock(&r->m); r->closed = 1; pthread_cond_broadcast(&r->not_empty); pthread_mutex_unlock(&r->m); }
static void *producer(void *arg) { int id = *(int *)arg; for (int i = 0; i < 100; i++) ring_put(&ring, id * 1000 + i); return NULL; }
static void *consumer(void *arg) { long *sum = arg; int v; while (ring_get(&ring, &v)) *sum += v; return NULL; }
int main(void) {
  pthread_t p[3], c[2]; int ids[3]; long sums[2] = {0, 0};
  for (int i = 0; i < 2; i++) if (pthread_create(&c[i], NULL, consumer, &sums[i])) exit(1);
  for (int i = 0; i < 3; i++) { ids[i] = i; if (pthread_create(&p[i], NULL, producer, &ids[i])) exit(1); }
  for (int i = 0; i < 3; i++) pthread_join(p[i], NULL);
  ring_close(&ring);
  for (int i = 0; i < 2; i++) pthread_join(c[i], NULL);
  printf("%ld\n", sums[0] + sums[1]);
}
