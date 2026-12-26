// RFC 0067, amendments 16 and 17: 'pthread_exit(value)' returns 'value' from
// the thread, and leaves the function as 'return' does.
// RUN: %weavec_cc -std=gnu23 -fweavec-safe -Xclang -verify -c %s -o %t.o
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <weavec.h>

struct box {
  int *WEAVEC_OWNED p;
};

static void *WEAVEC_OWNED makes(void *given) {
  (void)given;
  int *n = malloc(sizeof *n);
  if (n == NULL)
    pthread_exit(NULL);
  *n = 3;
  pthread_exit(n);
}

static void *adds(void *given) {
  const intptr_t n = (intptr_t)given;
  pthread_exit((void *)(n + 1));
}

// Threads of one array, joined by their own indexes.
int run(void) {
  pthread_t threads[2];
  if (pthread_create(&threads[0], NULL, makes, NULL) != 0)
    return -1;
  void *made = NULL;
  pthread_join(threads[0], &made);
  free(made);
  if (pthread_create(&threads[1], NULL, adds, (void *)4L) != 0)
    return -1;
  void *result = NULL;
  pthread_join(threads[1], &result);
  return (int)(intptr_t)result;
}

static void *WEAVEC_OWNED twice(void *given) {
  struct box *box = given;
  pthread_exit(box->p); // expected-error {{'given->p' is left moved when 'twice' returns [weavec-safe:owner-moved]}} expected-note {{choice: write 'box->p = NULL;' next}}
}

static void *lost(void *given) { // expected-note {{fix (likely): declare it 'static void *WEAVEC_OWNED lost'}}
  (void)given;
  int *n = malloc(sizeof *n);
  pthread_exit(n); // expected-error {{'n' owns a block and 'lost' does not return an owner [weavec-safe:owner-leak]}}
}

static void *leaves(void *given) {
  (void)given;
  int *n = calloc(1, sizeof *n); // expected-note {{'n' owns a block since here}}
  pthread_exit(NULL); // expected-error {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
}

// Its caller may be a thread whose result is a block.
static void helper(int *n) {
  pthread_exit(n); // expected-error {{'n' is what the thread returns, and 'helper' is no function that only threads run [weavec-safe:thread-send]}} expected-note {{return it to the function that the thread starts with}}
}

static void *reads(void *given) {
  int *n = given;
  if (*n == 1)
    helper(n);
  return NULL;
}

int main(void) {
  int n = 0;
  pthread_t thread;
  if (pthread_create(&thread, NULL, reads, &n) != 0) // expected-note {{the thread was started with it here}}
    return 1;
  pthread_exit(NULL); // expected-error {{returning while a thread may still use 'n' [weavec-safe:thread-lent]}}
}
// expected-note@* 1+ {{explains this rule}}
// expected-note@* {{errors carry a fix}}
