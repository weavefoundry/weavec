// RFC 0067 amendment 28: a function that is called with a lock held, gives it
// back and takes it again (as a wait does): its caller goes on holding it, and
// what the caller had of the guarded data may be gone.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <pthread.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  int value;
  struct node *WEAVEC_OWNED next;
};
struct pool {
  pthread_mutex_t lock;
  pthread_cond_t some;
  struct node *WEAVEC_OWNED head;
  int queued, done;
};
void work(int n);

static void run_one(struct pool *WEAVEC_LOCKED p) {
  int n = p->queued--;
  pthread_mutex_unlock(&p->lock);
  work(n);
  pthread_mutex_lock(&p->lock);
  p->done++;
}
void run_all(struct pool *p) {
  pthread_mutex_lock(&p->lock);
  while (p->queued > 0)
    run_one(p);
  pthread_mutex_unlock(&p->lock);
}
int across(struct pool *p) {
  pthread_mutex_lock(&p->lock);
  struct node *h = p->head;
  run_one(p);
  int r = h ? h->value : 0; // expected-error {{'h' was taken from 'p' before the call to 'run_one', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
  pthread_mutex_unlock(&p->lock);
  return r;
}

// Other files call it too.
void wait_some(struct pool *WEAVEC_LOCKED p) {
  while (p->queued == 0)
    pthread_cond_wait(&p->some, &p->lock);
}
void again(struct pool *WEAVEC_LOCKED p) {
  pthread_mutex_unlock(&p->lock);
  pthread_mutex_lock(&p->lock);
}
void gives(struct pool *WEAVEC_LOCKED p) {
  pthread_mutex_unlock(&p->lock);
} // expected-error {{returning while 'p->lock' is not held, which the caller goes on to hold [weavec-safe:lock-held]}}
int acrossAWait(struct pool *p) {
  pthread_mutex_lock(&p->lock);
  struct node *h = p->head;
  wait_some(p);
  int r = h ? h->value : 0; // expected-error {{'h' was taken from 'p' before the call to 'wait_some', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
  h = p->head;
  r += h ? h->value : 0;
  pthread_mutex_unlock(&p->lock);
  return r;
}

// By way of another.
static void outer(struct pool *WEAVEC_LOCKED p) { wait_some(p); }
int acrossTwo(struct pool *p) {
  pthread_mutex_lock(&p->lock);
  struct node *h = p->head;
  outer(p);
  int r = h ? h->value : 0; // expected-error {{'h' was taken from 'p' before the call to 'outer', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
  pthread_mutex_unlock(&p->lock);
  return r;
}

// With no annotation: each caller in the file holds the lock.
static void relock(struct pool *p) {
  pthread_mutex_unlock(&p->lock);
  pthread_mutex_lock(&p->lock);
}
int acrossRelock(struct pool *p) {
  pthread_mutex_lock(&p->lock);
  struct node *h = p->head;
  relock(p);
  int r = h ? h->value : 0; // expected-error {{'h' was taken from 'p' before the call to 'relock', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
  pthread_mutex_unlock(&p->lock);
  return r;
}

// It preserves nothing: another thread may release a block meanwhile.
void preserves(struct pool *WEAVEC_PRESERVES WEAVEC_LOCKED p) {
  pthread_mutex_unlock(&p->lock); // expected-error {{'p' is WEAVEC_PRESERVES, and 'preserves' gives a lock back, and another thread may then release what 'p' owns [weavec-safe:owner-path]}}
  pthread_mutex_lock(&p->lock);
}

// A function that takes the lock itself is another matter: no caller holds it.
static void push(struct pool *p, struct node *WEAVEC_OWNED n) {
  pthread_mutex_lock(&p->lock);
  n->next = p->head;
  p->head = n;
  pthread_mutex_unlock(&p->lock);
}
int adds(struct pool *p) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return -1;
  struct node *WEAVEC_OWNED other = calloc(1, sizeof *other);
  if (other)
    push(p, n);
  else
    free(n);
  int r = other ? other->value : 0;
  free(other);
  return r;
}
