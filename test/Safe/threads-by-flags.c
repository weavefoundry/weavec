// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0067, amendment 33: a thread that is joined, and a lock that is held,
// where a flag or a repeated test says so.
#include <pthread.h>
#include <stdbool.h>
#include <weavec.h>

struct sum {
  int total;
};

static void *count(void *arg) {
  struct sum *s = arg;
  s->total++;
  return NULL;
}

// The flag is the call's answer.
int answer(void) {
  struct sum s = {0};
  pthread_t t;
  int started = pthread_create(&t, NULL, count, &s) == 0;
  if (started)
    pthread_join(t, NULL);
  return s.total;
}

int negated(void) {
  struct sum s = {0};
  pthread_t t;
  bool started = !pthread_create(&t, NULL, count, &s);
  if (!started)
    return -1;
  pthread_join(t, NULL);
  return s.total;
}

// Or is set beside it.
int set(void) {
  struct sum s = {0};
  pthread_t t;
  bool started = false;
  if (pthread_create(&t, NULL, count, &s) == 0)
    started = true;
  if (started)
    pthread_join(t, NULL);
  return s.total;
}

// One of two parts is done here where the thread did not start.
int two(void) {
  struct sum a = {0};
  struct sum b = {0};
  pthread_t t;
  int failed = pthread_create(&t, NULL, count, &a);
  count(&b);
  if (failed)
    count(&a);
  else
    pthread_join(t, NULL);
  return a.total + b.total;
}

// A test that is made twice.
int optional(bool parallel) {
  struct sum s = {0};
  pthread_t t;
  if (parallel && pthread_create(&t, NULL, count, &s) != 0)
    return -1;
  if (parallel)
    pthread_join(t, NULL);
  return s.total;
}

// A lock that is taken under a flag.
struct shared {
  pthread_mutex_t lock;
  int value;
};
void add(struct shared *c, bool locked) {
  if (locked)
    pthread_mutex_lock(&c->lock);
// expected-error@+1 {{'c->value' is used and 'c->lock' is not held here [weavec-safe:lock-held]}}
  c->value++; // bad
  if (locked)
    pthread_mutex_unlock(&c->lock);
// expected-error@+1 {{returning while 'c->lock' is held [weavec-safe:lock-held]}}
}
void add_all(struct shared *c, bool twice) {
  pthread_mutex_lock(&c->lock);
  c->value++;
  if (twice)
    pthread_mutex_unlock(&c->lock);
  if (twice)
    pthread_mutex_lock(&c->lock);
  c->value++;
  pthread_mutex_unlock(&c->lock);
}

// The other way round.
int inverted(void) {
  struct sum s = {0};
  pthread_t t;
  int started = pthread_create(&t, NULL, count, &s) == 0;
  if (!started)
    pthread_join(t, NULL);
// expected-error@+2 {{'s' is used while a thread still has it [weavec-safe:thread-lent]}}
// expected-error@+1 {{returning while a thread may still use 's' [weavec-safe:thread-lent]}}
  return s.total; // bad
}

int before(void) {
  struct sum s = {0};
  pthread_t t;
  bool started = pthread_create(&t, NULL, count, &s) == 0;
// expected-error@+1 {{'s' is used while a thread still has it [weavec-safe:thread-lent]}}
  s.total = 1; // bad
  if (started)
    pthread_join(t, NULL);
  return s.total;
}

int changed(bool parallel) {
  struct sum s = {0};
  pthread_t t;
  if (parallel && pthread_create(&t, NULL, count, &s) != 0)
    return -1;
  parallel = false;
  if (parallel)
    pthread_join(t, NULL);
// expected-error@+2 {{'s' is used while a thread still has it [weavec-safe:thread-lent]}}
// expected-error@+1 {{returning while a thread may still use 's' [weavec-safe:thread-lent]}}
  return s.total; // bad
}

int forgotten(void) {
  struct sum s = {0};
  pthread_t t;
  bool started = false;
  if (pthread_create(&t, NULL, count, &s) == 0)
    started = true;
  if (started)
// expected-error@+1 {{'s' is used while a thread still has it [weavec-safe:thread-lent]}}
    s.total = 0; // bad
  if (started)
    pthread_join(t, NULL);
  return s.total;
}

// The flag is of the second thread.
int second(void) {
  struct sum a = {0};
  struct sum b = {0};
  pthread_t t, u;
  bool started = pthread_create(&t, NULL, count, &a) == 0;
  bool other = pthread_create(&u, NULL, count, &b) == 0;
  if (other)
    pthread_join(t, NULL);
  if (other)
    pthread_join(u, NULL);
  (void)started;
// expected-error@+2 {{'a' is used while a thread still has it [weavec-safe:thread-lent]}}
// expected-error@+1 {{returning while a thread may still use 'a' [weavec-safe:thread-lent]}}
  return a.total + b.total; // bad
}
