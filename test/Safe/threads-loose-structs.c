// RFC 0067 amendment 22: a struct with no lock whose members are each safe, or
// not changed while threads share it, is shared: also if it is one of its
// members that has a lock.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <pthread.h>
#include <stdlib.h>
#include <weavec.h>

struct queue {
  pthread_mutex_t lock;
  int count;
};
struct server {
  int port;
  int served;
  struct queue queue;
  pthread_t worker;
};

static void *worker(void *given) {
  struct server *s = given;
  pthread_mutex_lock(&s->queue.lock);
  s->queue.count += s->port; // expected-error {{'s->port' may be used by two threads at once}}
  pthread_mutex_unlock(&s->queue.lock);
  s->served++;    // expected-error {{'s->served' may be used by two threads at once, and 'struct server' has no lock [weavec-safe:thread-share]}}
  s->queue.count = 0; // expected-error {{'s->queue.count' is used and 's->queue.lock' is not held here [weavec-safe:lock-held]}}
  return NULL;
}

struct server *WEAVEC_OWNED start(void) {
  struct server *s = calloc(1, sizeof *s);
  if (!s)
    return NULL;
  s->port = 80;
  pthread_mutex_init(&s->queue.lock, NULL);
  if (pthread_create(&s->worker, NULL, worker, s) != 0) {
    free(s);
    return NULL;
  }
  return s;
}
void stop(struct server *WEAVEC_OWNED s) {
  pthread_join(s->worker, NULL);
  free(s);
}

void copyOut(struct server *s, struct server *WEAVEC_UNSHARED to) {
  to->port = s->port; // expected-error {{'s->port' may be used by two threads at once}}
  *to = *s; // expected-error {{'*s' is copied as a whole, with what the lock in 'queue' guards [weavec-safe:thread-share]}}
}
// (It changes the port too, which the others go by.)
void reset(struct server *s) {
  *s = (struct server){.port = 1}; // expected-error {{'*s' is written as a whole, and another thread may have it [weavec-safe:thread-share]}}
}

// The literal is the function's own.
void init(struct queue *WEAVEC_UNSHARED q) {
  *q = (struct queue){0};
  pthread_mutex_init(&q->lock, NULL);
}
