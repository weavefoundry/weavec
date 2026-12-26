// RUN: %weavec_cc -fweavec-safe -Xclang -verify -c %s -o %t.o
// RFC 0067 §3: a struct's lock guards its other members in safe C.
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <threads.h>
#include <weavec.h>

struct job {
  struct job *WEAVEC_OWNED next;
  int value;
};
struct queue {
  pthread_mutex_t lock;
  pthread_cond_t ready;
  struct job *WEAVEC_OWNED head;
  long count;
  _Atomic long seen; // (any thread may use it)
};

// The lock is held for each use of a member.
long counted(struct queue *q) {
  q->seen++;
  pthread_mutex_lock(&q->lock);
  long count = q->count;
  pthread_mutex_unlock(&q->lock);
  return count + q->count; // expected-error {{'q->count' is used and 'q->lock' is not held here [weavec-safe:lock-held]}} expected-note {{take 'q->lock' before this and give it back after the last use; or declare the parameter 'WEAVEC_LOCKED', if every caller holds it, or 'WEAVEC_UNSHARED', if no other thread has 'q' yet}}
}

// Given back once, on each path.
int early(struct queue *q) {
  pthread_mutex_lock(&q->lock); // expected-note {{taken here: give it back before each return}}
  if (q->head == NULL)
    return -1; // expected-error {{returning while 'q->lock' is held}}
  int value = q->head->value;
  pthread_mutex_unlock(&q->lock);
  return value;
}
void twice(struct queue *q) {
  pthread_mutex_lock(&q->lock); // expected-note {{taken here; a second time waits for itself for ever}}
  pthread_mutex_lock(&q->lock); // expected-error {{'q->lock' is taken and is held already}}
  pthread_mutex_unlock(&q->lock);
}

// What the lock guards is not used once it was given back.
int first(struct queue *q) {
  pthread_mutex_lock(&q->lock);
  struct job *j = q->head;
  pthread_mutex_unlock(&q->lock); // expected-note {{given back here}}
  return j != NULL ? j->value : 0; // expected-error {{'j' points into what 'q->lock' guards, which was given back [weavec-safe:stale-borrow]}}
}
struct job *WEAVEC_OWNED taken(struct queue *q) {
  pthread_mutex_lock(&q->lock);
  while (q->head == NULL)
    pthread_cond_wait(&q->ready, &q->lock);
  struct job *j = q->head;
  q->head = j->next;
  j->next = NULL;
  pthread_mutex_unlock(&q->lock);
  return j;
}
void waits(struct queue *q) {
  pthread_mutex_lock(&q->lock);
  struct job *j = q->head;
  pthread_cond_wait(&q->ready, &q->lock); // expected-note {{given back here}}
  if (j != NULL)
    j->value++; // expected-error {{'j' points into what 'q->lock' guards, which was given back}}
  pthread_mutex_unlock(&q->lock);
}

// Functions whose callers hold the lock.
static void push(struct queue *WEAVEC_LOCKED q, struct job *WEAVEC_OWNED j) { // expected-note {{the parameter is 'WEAVEC_LOCKED': take 'lock' before the call}}
  j->next = q->head;
  q->head = j;
  q->count++;
}
void adds(struct queue *q, struct job *WEAVEC_OWNED j, struct job *WEAVEC_OWNED k) {
  pthread_mutex_lock(&q->lock);
  push(q, j);
  pthread_mutex_unlock(&q->lock);
  push(q, k); // expected-error {{'push' is called and the lock of 'q' is not held here}}
}

// A lock that may not have been taken.
bool tries(struct queue *q) {
  if (pthread_mutex_trylock(&q->lock) != 0)
    return false;
  q->count++;
  pthread_mutex_unlock(&q->lock);
  return true;
}
void hopes(struct queue *q) {
  pthread_mutex_trylock(&q->lock);
  q->count++; // expected-error {{'q->count' is used and 'q->lock' is not held here}} expected-note {{ask whether the call took the lock}}
}

// A lock for readers and writers.
struct table {
  pthread_rwlock_t lock;
  int slots[8];
};
int reads(struct table *t, unsigned i) {
  pthread_rwlock_rdlock(&t->lock); // expected-note {{other threads read it at the same time}}
  int value = t->slots[i % 8];
  t->slots[0] = value; // expected-error {{'t->slots' is changed while 't->lock' is held to read}}
  pthread_rwlock_unlock(&t->lock);
  return value;
}
void writes(struct table *t, unsigned i) {
  pthread_rwlock_wrlock(&t->lock);
  t->slots[i % 8] = 1;
  pthread_rwlock_unlock(&t->lock);
}

// C11's locks.
struct counter {
  mtx_t lock;
  long value;
};
long next(struct counter *c) {
  mtx_lock(&c->lock);
  long value = ++c->value;
  mtx_unlock(&c->lock);
  return value;
}
long bare(struct counter *c) {
  return c->value; // expected-error {{'c->value' is used and 'c->lock' is not held here}} expected-note {{take 'c->lock' before this}}
}

// An object that no other thread has yet needs no lock.
struct queue *WEAVEC_OWNED queue_new(void) {
  struct queue *q = calloc(1, sizeof *q);
  if (q == NULL)
    return NULL;
  q->count = 0;
  if (pthread_mutex_init(&q->lock, NULL) != 0) {
    free(q);
    return NULL;
  }
  return q;
}
void queue_clear(struct queue *q) { // expected-note 2 {{fix (likely): declare it 'struct queue *WEAVEC_UNSHARED q'; it makes or destroys the lock}}
  q->count = 0; // expected-error {{'q->count' is used and 'q->lock' is not held here}}
  pthread_mutex_destroy(&q->lock); // expected-error {{'q->lock' is made or destroyed, and another thread may have the object [weavec-safe:thread-share]}}
}
// expected-note@* {{explains this rule}}
// expected-note@* {{errors carry a fix}}
