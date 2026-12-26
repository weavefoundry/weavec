// `pthread_t` is a pointer on Darwin: the address of a member that is one is no
// address of a pointer field, and a struct that holds one can be shared
// (RFC 0067).
// RUN: %weavec_cc -fweavec-safe -isystem %S/Inputs/opaque-threads -fsyntax-only -Xclang -verify %s
// expected-no-diagnostics
#include <pthread.h>
#include <stdatomic.h>
#include <weavec.h>

struct worker {
  atomic_int stop;
  pthread_t thread;
  pthread_t others[2];
};

static void *work(void *given) {
  struct worker *worker = given;
  while (!worker->stop)
    ;
  return NULL;
}

struct worker *WEAVEC_OWNED worker_new(void) {
  struct worker *worker = calloc(1, sizeof *worker);
  if (worker == NULL)
    return NULL;
  if (pthread_create(&worker->thread, NULL, work, worker) != 0) {
    free(worker);
    return NULL;
  }
  return worker;
}

void worker_drop(struct worker *WEAVEC_OWNED worker) {
  worker->stop = 1;
  pthread_join(worker->thread, NULL);
  free(worker);
}
