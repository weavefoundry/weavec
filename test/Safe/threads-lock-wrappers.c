// A 'static' function that is only called may take a lock and leave it to its
// caller, or give back one that its caller took (RFC 0067 §3); the address of a
// lock goes to nothing else.
//
// RUN: %weavec_cc -std=gnu23 -fweavec-safe -fsyntax-only -Xclang -verify %s

#include <pthread.h>
#include <stdlib.h>
#include <weavec.h>

struct counter {
  pthread_mutex_t lock;
  long n;
};

static void xlock(pthread_mutex_t *lock) {
  if (pthread_mutex_lock(lock) != 0)
    abort();
}
static void xunlock(pthread_mutex_t *lock) {
  if (pthread_mutex_unlock(lock) != 0)
    abort();
}
static void twice(pthread_mutex_t *lock) {
  xunlock(lock);
  xlock(lock);
}
static void enter(struct counter *c) { pthread_mutex_lock(&c->lock); }
static void leave(struct counter *c) { pthread_mutex_unlock(&c->lock); }

void add(struct counter *c) {
  xlock(&c->lock);
  c->n++;
  twice(&c->lock);
  c->n++;
  xunlock(&c->lock);
}

void addWithin(struct counter *c) {
  enter(c);
  c->n++;
  leave(c);
}

void addAfter(struct counter *c) {
  enter(c);
  leave(c);
  c->n++; // expected-error {{'c->n' is used and 'c->lock' is not held here [weavec-safe:lock-held]}} expected-note {{explains this rule}} expected-note {{take 'c->lock' before this and give it back after the last use}}
}

void forgets(struct counter *c) {
  enter(c); // expected-note {{taken here: give it back before each return}}
  c->n++;
} // expected-error {{returning while 'c->lock' is held [weavec-safe:lock-held]}}

void again(struct counter *c) {
  xlock(&c->lock); // expected-note {{taken here; a second time waits for itself for ever}}
  enter(c); // expected-error {{'enter' takes 'c->lock', which is held already [weavec-safe:lock-held]}}
  leave(c);
}

void early(struct counter *c) {
  xunlock(&c->lock); // expected-error {{'xunlock' gives back 'c->lock', which is not held here [weavec-safe:lock-held]}} expected-note {{it was not taken on every path to this call}}
}

// Whoever has the address can give the lock back unseen.
void unseen(pthread_mutex_t *lock);
static void sometimes(pthread_mutex_t *WEAVEC_ESCAPES lock, pthread_mutex_t **kept) {
  xunlock(lock);
  *kept = lock;
}
void given(struct counter *WEAVEC_ESCAPES c) {
  unseen(&c->lock); // expected-error {{the address of the lock 'c->lock' leaves the calls that take it and give it back [weavec-safe:lock-held]}} expected-note {{whoever has it could give the lock back unseen}}
  pthread_mutex_t *same = &c->lock; // expected-error {{the address of the lock 'c->lock' leaves the calls that take it and give it back [weavec-safe:lock-held]}} expected-note {{whoever has it could give the lock back unseen}}
  pthread_mutex_t *kept = same;
  sometimes(&c->lock, &kept); // expected-error {{the address of the lock 'c->lock' leaves the calls that take it and give it back [weavec-safe:lock-held]}} expected-note {{whoever has it could give the lock back unseen}}
}

// The same with a lock of the file.
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static long total;

static void lockAll(void) { pthread_mutex_lock(&lock); }
static void unlockAll(void) { pthread_mutex_unlock(&lock); }

static void *worker(void *given) {
  (void)given;
  lockAll();
  total++; // expected-note {{it is held where 'total' is used here: take it before this and give it back after the last use}}
  unlockAll();
  xlock(&lock);
  total++;
  xunlock(&lock);
  total++; // expected-error {{'total' is used and 'lock' is not held here [weavec-safe:lock-held]}}
  return NULL;
}

int main(void) {
  total = 1;
  pthread_t thread;
  if (pthread_create(&thread, NULL, worker, NULL) != 0)
    return 1;
  pthread_join(thread, NULL);
  return total == 3 ? 0 : 1;
}
