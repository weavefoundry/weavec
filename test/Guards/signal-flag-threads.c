// RFC 0067 amendment 26: a signal handler sets its flag while a thread runs.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t -pthread
// RUN: %t | FileCheck %s
// CHECK: quit 1
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <weavec.h>

static volatile sig_atomic_t quit;
static void on_term(int number) {
  (void)number;
  quit = 1;
}

static void *work(void *unused) {
  (void)unused;
  while (!quit)
    ;
  return NULL;
}

int main(void) {
  pthread_t thread;
  signal(SIGTERM, on_term);
  if (pthread_create(&thread, NULL, work, NULL) != 0)
    return 1;
  raise(SIGTERM);
  pthread_join(thread, NULL);
  printf("quit %d\n", (int)quit);
  return 0;
}
