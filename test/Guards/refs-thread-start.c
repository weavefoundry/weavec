// RFC 0058 §3.3, §5, amendment 19: the argument a thread start gives the
// new thread (`pthread_create`'s last) is kept by the thread, so it marks
// its block: a job released while its thread still holds it is not the next
// job's block, and the thread's read of it stops (it read the next job's
// id, 77, when the start made no mark).
// RUN: %weavec_cc -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --check-prefix=IR
// RUN: %weavec_cc -O2 -fweavec-safe -pthread %s -o %t
// RUN: not --crash %t 2>&1 | FileCheck %s --implicit-check-not='the thread read'
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct job {
  long id;
  long cost;
};

static atomic_int stage;
static atomic_long seen;

// CHECK: heap-use-after-free at {{.*}}refs-thread-start.c:[[@LINE+1]]: read of 16 bytes
__attribute__((noinline)) static long idOf(const struct job *job) { return job->id; }

WEAVEC_GUARDED static void *run(void *argument) {
  while (atomic_load(&stage) != 1) {
  }
  atomic_store(&seen, idOf(argument));
  return NULL;
}

// The attributes are read by the call, not kept.
// IR-LABEL: define {{.*}} @start(
// IR-COUNT-1: store i8 1, ptr
// IR-NOT: store i8 1, ptr
// IR: call i32 @pthread_create(
WEAVEC_GUARDED __attribute__((noinline)) int start(pthread_t *thread, const pthread_attr_t *attributes,
                                                   struct job *job) {
  return pthread_create(thread, attributes, run, job);
}

struct queue {
  struct job *WEAVEC_OWNED slot;
};

__attribute__((noinline)) static void replace(struct queue *queue, long id) {
  free(queue->slot);
  queue->slot = calloc(1, sizeof(struct job));
  if (queue->slot == NULL)
    exit(1);
  queue->slot->id = id;
}

WEAVEC_GUARDED int main(void) {
  pthread_t thread;
  struct queue queue = {0};
  replace(&queue, 5);
  if (start(&thread, NULL, queue.slot) != 0)
    return 1;
  replace(&queue, 77);
  atomic_store(&stage, 1);
  pthread_join(thread, NULL);
  printf("the thread read %ld\n", atomic_load(&seen));
  free(queue.slot);
  return 0;
}
