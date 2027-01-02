// RFC 0043 amendment 195: a list whose lock was given back for a while is
// appended to as any other: the compiler tests that it had no head.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <pthread.h>
#include <stddef.h>
#include <weavec.h>
struct job {
  struct job *WEAVEC_OWNED next;
  int id;
};
struct queue {
  pthread_mutex_t lock;
  pthread_cond_t room;
  struct job *WEAVEC_OWNED head;
  struct job *tail;
  size_t length;
};
void push(struct queue *q, struct job *WEAVEC_OWNED job) {
  pthread_mutex_lock(&q->lock);
  while (q->length > 9)
    pthread_cond_wait(&q->room, &q->lock);
  if (q->tail)
    q->tail->next = job;
  else
    q->head = job;
  q->tail = job;
  q->length++;
  pthread_mutex_unlock(&q->lock);
}
// (No list that starts there.)
void replace(struct queue *q, struct job *WEAVEC_OWNED job) {
  pthread_mutex_lock(&q->lock);
  while (q->length > 9)
    pthread_cond_wait(&q->room, &q->lock);
  q->head = job; // expected-error {{'q->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  q->tail = job;
  pthread_mutex_unlock(&q->lock);
}
