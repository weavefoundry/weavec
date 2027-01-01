// RFC 0051 amendment 24: a handler that only sets a `volatile sig_atomic_t`
// is registered by a safe function, and stops the program's loop.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// (RFC 0041 amendment 48.)
// RUN: %weavec_cc -fno-builtin -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -DRUN %s -o %t && %t
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

static volatile sig_atomic_t stopped;
static atomic_int last;
static void on_stop(int signal) {
  (void)signal;
  stopped = 1;
  atomic_store(&last, signal);
}

static int watch(void) {
  struct sigaction action;
  memset(&action, 0, sizeof action);
  action.sa_handler = on_stop;
  sigemptyset(&action.sa_mask);
  if (sigaction(SIGTERM, &action, NULL) != 0)
    return -1;
  struct sigaction second = {.sa_handler = on_stop, .sa_flags = SA_RESTART};
  return sigaction(SIGINT, &second, NULL);
}

#ifndef RUN
static int counts;
static void on_count(int signal) { counts += signal; }
static void on_loop(int signal) {
  while (!stopped)
    stopped = signal;
}
void refused(void) {
  signal(SIGINT, on_count); // expected-error {{[weavec-safe:signal-handler]}}
  signal(SIGINT, on_loop);
  struct sigaction action = {.sa_handler = on_count};
  sigaction(SIGINT, &action, NULL); // expected-error {{[weavec-safe:signal-handler]}}
}
#endif

int main(void) {
  if (watch() != 0)
    return 1;
  int rounds = 0;
  while (!stopped)
    if (++rounds == 10)
      raise(SIGTERM);
  return rounds == 10 && atomic_load(&last) == SIGTERM ? 0 : 2;
}
