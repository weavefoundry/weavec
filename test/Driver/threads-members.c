// RFC 0067 amendment 23: a struct in a header. A file that reads a member
// without the lock goes by the others not changing it, which the link and
// `weavec check` compare; so does one whose threads share a struct with no lock.
// RUN: rm -rf %t && split-file %s %t && cd %t
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -c main.c -o main.o
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -c job.c -o job.o
// RUN: %weavec_cc main.o job.o -o prog -lpthread
// RUN: ./prog
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec check main.c job.c -- -std=gnu17
//
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -DRENUMBER -c job.c -o renumber.o
// RUN: not %weavec_cc main.o renumber.o -o prog -lpthread 2>&1 | FileCheck %s --check-prefix=LOCK
// RUN: env WEAVEC_CACHE_DIR=%t/cache not %weavec check main.c job.c -- -std=gnu17 -DRENUMBER 2>&1 | FileCheck %s --check-prefix=LOCK
//
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -DMOVE -c job.c -o move.o
// RUN: not %weavec_cc main.o move.o -o prog -lpthread 2>&1 | FileCheck %s --check-prefix=LOOSE

// LOCK-DAG: 'id' of 'struct job' is read without 'lock', and another file changes it [weavec-safe:lock-held]
// LOCK-DAG: main.c:6:14: 
// LOCK-DAG: job.c:{{[0-9:]+}}: note: it is changed here, where other threads may have the object: declare the parameter 'WEAVEC_UNSHARED' if none has it yet; otherwise take 'lock' where it is read too
// LOOSE: 'port' of 'struct server' may be used by two threads at once, and the struct has no lock [weavec-safe:thread-share]
// LOOSE: main.c:{{[0-9:]+}}: note: threads share this one
// LOOSE: job.c:{{[0-9:]+}}: note: it is changed here, where other threads may have the object: declare the parameter 'WEAVEC_UNSHARED' if none has it yet; otherwise make the member '_Atomic', or give the struct a lock

//--- job.h
#include <pthread.h>
#include <weavec.h>
struct job { pthread_mutex_t lock; int id; int runs; };
struct server { int port; struct job job; pthread_t worker; };
void job_init(struct job *WEAVEC_UNSHARED job, int id);
void job_ran(struct job *job);
void server_init(struct server *WEAVEC_UNSHARED s, int port);
void server_touch(struct server *s);
//--- main.c
#include <stdlib.h>
#include "job.h"
static void *work(void *given) {
  struct server *s = given;
  job_ran(&s->job);
  if (s->job.id != 7 || s->port != 80)
    abort();
  return NULL;
}
struct server *WEAVEC_OWNED start(void) {
  struct server *s = calloc(1, sizeof *s);
  if (!s)
    return NULL;
  server_init(s, 80);
  if (pthread_create(&s->worker, NULL, work, s) != 0) {
    free(s);
    return NULL;
  }
  return s;
}
int main(void) {
  struct server *s = start();
  if (!s)
    return 1;
  server_touch(s);
  pthread_join(s->worker, NULL);
  free(s);
  return 0;
}
//--- job.c
#include "job.h"
void job_init(struct job *WEAVEC_UNSHARED job, int id) {
  pthread_mutex_init(&job->lock, NULL);
  job->id = id;
}
void job_ran(struct job *job) {
  pthread_mutex_lock(&job->lock);
  job->runs++;
#ifdef RENUMBER
  job->id++;
#endif
  pthread_mutex_unlock(&job->lock);
}
void server_init(struct server *WEAVEC_UNSHARED s, int port) {
  s->port = port;
  job_init(&s->job, 7);
}
void server_touch(struct server *s) {
#ifdef MOVE
  s->port++;
#endif
  job_ran(&s->job);
}
