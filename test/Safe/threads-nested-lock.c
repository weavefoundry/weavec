// RFC 0067 amendment 28: a struct whose lock is in a member struct (a common
// first part), or that has an atomic member only, is shared, and none of its own
// members has a lock: a function that takes no lock is checked too.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct base {
  pthread_mutex_t lock;
};
struct work {
  struct base base;
  char *WEAVEC_OWNED text;
  long n;
};
static void *run(void *arg) {
  struct work *w = arg;
  free(w->text); // expected-error {{'w->text' may be used by two threads at once, and 'struct work' has no lock [weavec-safe:thread-share]}}
  w->text = strdup("text"); // expected-error {{'w->text' may be used by two threads at once, and 'struct work' has no lock [weavec-safe:thread-share]}}
  w->n++; // expected-error {{'w->n' may be used by two threads at once, and 'struct work' has no lock [weavec-safe:thread-share]}}
  return NULL;
}

struct counter {
  _Atomic int hits;
  long n;
  int limit;
};
static void *count(void *arg) {
  struct counter *c = arg;
  if (c->hits < c->limit)
    c->n++; // expected-error {{'c->n' may be used by two threads at once, and 'struct counter' has no lock [weavec-safe:thread-share]}}
  c->hits++;
  return NULL;
}

int main(void) {
  struct work work = {{PTHREAD_MUTEX_INITIALIZER}, NULL, 0};
  struct counter counter = {0, 0, 10};
  pthread_t a, b, c, d;
  if (pthread_create(&a, NULL, run, &work) != 0)
    exit(1);
  if (pthread_create(&b, NULL, run, &work) == 0)
    pthread_join(b, NULL);
  pthread_join(a, NULL);
  if (pthread_create(&c, NULL, count, &counter) != 0)
    exit(1);
  if (pthread_create(&d, NULL, count, &counter) == 0)
    pthread_join(d, NULL);
  pthread_join(c, NULL);
  free(work.text);
  return 0;
}
