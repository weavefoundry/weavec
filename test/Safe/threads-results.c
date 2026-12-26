// RUN: %weavec_cc -std=gnu23 -fweavec-safe -Xclang -verify -c %s -o %t.o
// RFC 0067 §5: a block that a thread returns belongs to the function that
// starts the thread and joins it.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct stats {
  long sum;
};
static void *WEAVEC_OWNED count(void *given) {
  const int *n = given;
  struct stats *stats = calloc(1, sizeof *stats);
  if (stats != NULL)
    for (int i = 0; i < *n; i++)
      stats->sum += i;
  return stats;
}
// (A number, which each join reads as one.)
static void *plain(void *given) {
  const long n = (long)given;
  return n < 0 ? NULL : (void *)(n * 3);
}

long taken(int n) {
  pthread_t thread;
  if (pthread_create(&thread, NULL, count, &n) != 0)
    return -1;
  void *result = NULL;
  pthread_join(thread, &result);
  struct stats *stats = result;
  const long sum = stats == NULL ? -1 : stats->sum;
  free(stats);
  return sum;
}
long several(int n) {
  pthread_t threads[4];
  int started = 0;
  for (; started < 4; started++)
    if (pthread_create(&threads[started], NULL, count, &n) != 0)
      break;
  long total = 0;
  for (int i = 0; i < started; i++) {
    void *result = NULL;
    pthread_join(threads[i], &result);
    const struct stats *stats = result;
    if (stats != NULL)
      total += stats->sum;
    free(result);
  }
  return total;
}
long number(int n) {
  pthread_t threads[2];
  void *results[2] = {NULL, NULL};
  if (pthread_create(&threads[0], NULL, plain, (void *)(long)n) != 0)
    return -1;
  const int status = pthread_create(&threads[1], NULL, plain, NULL);
  pthread_join(threads[0], &results[0]);
  if (status == 0)
    pthread_join(threads[1], &results[1]);
  return results[1] == NULL ? (long)results[0] : -1;
}

// A thread that reads what it is given, or whose result someone reads.
static void *reads(void *given) {
  const int *n = given;
  return *n == 0 ? NULL : (void *)1L; // expected-error {{an integer cannot become a pointer in a safe function [weavec-safe:int-to-pointer]}} expected-note {{keep the pointer itself}}
}
int forged(int n) {
  pthread_t thread;
  if (pthread_create(&thread, NULL, reads, (void *)(long)n) != 0) // expected-error {{an integer cannot become a pointer in a safe function}} expected-note {{keep the pointer itself}}
    return -1;
  void *result = NULL;
  pthread_join(thread, &result);
  const int *at = result;
  return at == NULL ? 0 : *at;
}

void leaked(int n) {
  pthread_t thread;
  if (pthread_create(&thread, NULL, count, &n) != 0)
    return;
  void *result = NULL;
  pthread_join(thread, &result); // expected-note {{'result' owns a block since here}}
} // expected-error {{'result' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
void dropped(int n) {
  pthread_t thread;
  if (pthread_create(&thread, NULL, count, &n) != 0)
    return;
  pthread_join(thread, NULL); // expected-error {{the thread returns a block, and this join drops it [weavec-safe:thread-send]}} expected-note {{take it, and release it: 'void *result = NULL; pthread_join(t, &result); free(result);'}}
}
int forgotten(pthread_t *thread) {
  return pthread_create(thread, NULL, count, NULL); // expected-error {{the thread returns a block, and nothing in 'forgotten' takes it [weavec-safe:thread-send]}} expected-note {{take it where this function joins the thread}}
}
static void *nothing(void *given) {
  return given == NULL ? NULL : NULL;
}
void either(int n) {
  pthread_t thread;
  if (n > 0) {
    if (pthread_create(&thread, NULL, count, &n) != 0) // expected-error {{the thread returns a block, and another with the same handle does not}} expected-note {{give each its own handle}}
      return;
  } else if (pthread_create(&thread, NULL, nothing, NULL) != 0) {
    return;
  }
  void *result = NULL;
  pthread_join(thread, &result);
  free(result);
}
void converted(int n) {
  pthread_t thread;
  if (pthread_create(&thread, NULL, count, &n) != 0)
    return;
  struct stats *stats = NULL;
  pthread_join(thread, (void **)&stats); // expected-error {{would read memory as a type that holds pointers [weavec-safe:pointer-cast]}} expected-note {{give the call a 'void *' variable, and assign that to yours after the call}}
  free(stats);
}
// expected-note@* 1+ {{explains this rule}}
