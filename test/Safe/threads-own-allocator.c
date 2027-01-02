// RFC 0067 amendment 27: a block that a function returns as a 'void *' is one
// that it made: no thread has it. One with a type may have its threads already.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <pthread.h>
#include <stdlib.h>
#include <weavec.h>

void *WEAVEC_OWNED xcalloc(size_t n, size_t size);
struct job {
  pthread_t thread;
  pthread_mutex_t lock;
  int value;
};
struct job *WEAVEC_OWNED job_start(void);

static void *work(void *p) {
  struct job *j = p;
  pthread_mutex_lock(&j->lock);
  j->value++;
  pthread_mutex_unlock(&j->lock);
  return NULL;
}

int made(void) {
  struct job *j = xcalloc(1, sizeof *j);
  pthread_mutex_init(&j->lock, NULL);
  j->value = 1;
  if (pthread_create(&j->thread, NULL, work, j) == 0)
    pthread_join(j->thread, NULL);
  free(j);
  return 0;
}

int started(void) {
  struct job *j = job_start();
  if (!j)
    return 1;
  j->value = 1; // expected-error {{'j->value' is used and 'j->lock' is not held here [weavec-safe:lock-held]}}
  pthread_join(j->thread, NULL);
  free(j);
  return 0;
}
