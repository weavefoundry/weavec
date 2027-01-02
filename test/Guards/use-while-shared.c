// RFC 0067 §7: where a function changes a global that threads read, or uses one
// that a lock guards without it, the program asks whether a thread runs.
//
// RUN: split-file %s %t
// RUN: %weavec_cc -std=gnu23 -g -O2 -fweavec-safe %t/alone.c -o %t/alone -lpthread
// RUN: %t/alone | FileCheck %s --check-prefix=ALONE
// RUN: %weavec_cc -std=gnu23 -g -O0 -fweavec-safe %t/alone.c -o %t/alone0 -lpthread
// RUN: %t/alone0 | FileCheck %s --check-prefix=ALONE
// RUN: not --crash %t/alone changed 2>&1 | FileCheck %s --check-prefix=CHANGED
// RUN: not --crash %t/alone0 changed 2>&1 | FileCheck %s --check-prefix=CHANGED
// RUN: not --crash %t/alone passed 2>&1 | FileCheck %s --check-prefix=PASSED
// RUN: not --crash %t/alone used 2>&1 | FileCheck %s --check-prefix=USED
// RUN: not --crash %t/alone member 2>&1 | FileCheck %s --check-prefix=MEMBER

// ALONE: run 14850 3
// CHANGED: weavec: use-while-shared at {{.*}}alone.c:[[#]]:[[#]]: 'verbose' is changed while another thread runs
// PASSED: weavec: use-while-shared at {{.*}}alone.c:[[#]]:[[#]]: 'limits' is changed while another thread runs
// USED: weavec: use-while-shared at {{.*}}alone.c:[[#]]:[[#]]: 'total' is used without 'lock' while another thread runs
// MEMBER: weavec: use-while-shared at {{.*}}alone.c:[[#]]:[[#]]: 'counter.n' is used without its lock while another thread runs

//--- alone.c
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <weavec.h>

static atomic_bool waits; // (The thread still runs when 'main' goes on.)
static bool verbose;
static int limits[4];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static long total;
static struct {
  pthread_mutex_t lock;
  int n;
} counter = {PTHREAD_MUTEX_INITIALIZER, 0};

static void *worker(void *given) {
  (void)given;
  for (int i = 0; i < limits[1]; i++) {
    pthread_mutex_lock(&lock);
    total += i;
    pthread_mutex_unlock(&lock);
  }
  pthread_mutex_lock(&counter.lock);
  counter.n++;
  pthread_mutex_unlock(&counter.lock);
  if (verbose)
    printf("run ");
  while (waits)
    sched_yield();
  return NULL;
}

static pthread_t start(void) {
  pthread_t thread;
  if (pthread_create(&thread, NULL, worker, NULL) != 0)
    return pthread_self();
  return thread;
}

int main(int argc, char **argv) {
  const char *how = argc > 1 ? argv[1] : "";
  waits = argc > 1;
  verbose = true;
  for (int i = 0; i < 4; i++)
    limits[i] = 100 * i;
  counter.n = 0;
  for (int round = 0; round < 3; round++) {
    const pthread_t thread = start();
    if (strcmp(how, "changed") == 0)
      verbose = false;
    if (strcmp(how, "passed") == 0)
      memset(limits, 0, sizeof limits);
    if (strcmp(how, "used") == 0)
      printf("%ld\n", total);
    if (strcmp(how, "member") == 0)
      printf("%d\n", counter.n);
    pthread_join(thread, NULL);
  }
  printf("%ld %d\n", total, counter.n);
  return 0;
}
