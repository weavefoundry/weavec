// RFC 0067 §7: options that `main` sets before it starts threads, and that the
// threads of other files read. Each file that changes one asks, when the
// program runs, that no thread does; the link and `weavec check` find a file
// that keeps the address of one, or does not know that others read it.
//
// RUN: rm -rf %t && split-file %s %t && cd %t
// RUN: %weavec_cc -std=gnu23 -O1 -fweavec-safe -c main.c -o main.o
// RUN: %weavec_cc -std=gnu23 -O1 -fweavec-safe -c work.c -o work.o
// RUN: %weavec_cc main.o work.o -o prog -lpthread
// RUN: ./prog | FileCheck %s --check-prefix=RUNS
// RUN: not --crash ./prog late 2>&1 | FileCheck %s --check-prefix=LATE
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec check main.c work.c -- -std=gnu23
//
// RUN: %weavec_cc -std=gnu23 -O1 -fweavec-safe -c keeps.c -o keeps.o
// RUN: not %weavec_cc main.o work.o keeps.o -o prog -lpthread 2>&1 | FileCheck %s --check-prefix=KEEPS
// RUN: env WEAVEC_CACHE_DIR=%t/cache not %weavec check main.c work.c keeps.c -- -std=gnu23 2>&1 | FileCheck %s --check-prefix=KEEPS
//
// RUN: %weavec_cc -std=gnu23 -O1 -fweavec-safe -DHIDDEN -c main.c -o hidden.o
// RUN: not %weavec_cc hidden.o work.o -o prog -lpthread 2>&1 | FileCheck %s --check-prefix=HIDDEN

// RUNS: verbose 12
// LATE: weavec: use-while-shared at main.c:18:5: 'verbose' is changed while another thread runs
// KEEPS: 'verbose' may be used by two threads at once, in 'worker' [weavec-safe:thread-share]
// KEEPS: note: used here
// KEEPS: a thread that is started here runs
// KEEPS: keeps.c:3:21: note: its address is kept here
// HIDDEN: 'verbose' may be used by two threads at once, in 'worker' [weavec-safe:thread-share]
// HIDDEN: main.c:15:3: note: it is changed here, and nothing in the file says that others use it: declare 'verbose' in a header that both include

//--- options.h
extern bool verbose;
extern int limit;
#include <pthread.h>
bool startWork(pthread_t *thread);

//--- main.c
#include <stdio.h>
#ifdef HIDDEN
#include <pthread.h>
bool startWork(pthread_t *thread);
#else
#include "options.h"
#endif

bool verbose;
int limit;

int main(int argc, char **argv) {
  (void)argv;
  limit = argc > 1 ? -1 : 12;
  verbose = true;
  pthread_t thread;
  if (startWork(&thread) && argc > 1)
    verbose = false;
  return pthread_join(thread, NULL);
}

//--- work.c
#include <sched.h>
#include <stdio.h>
#include "options.h"

static void *worker(void *given) {
  (void)given;
  if (verbose)
    printf("verbose ");
  printf("%d\n", limit);
  while (limit < 0)
    sched_yield();
  return NULL;
}

bool startWork(pthread_t *thread) {
  return pthread_create(thread, NULL, worker, NULL) == 0;
}

//--- keeps.c
#include "options.h"

bool *const flag = &verbose;
