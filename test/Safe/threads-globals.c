// RUN: %weavec_cc -fweavec-safe -Xclang -verify -c %s -o %t.o
// RFC 0067 §7: globals that two threads may use at once.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

static int total; // expected-note {{a thread runs 'work', which may call this function: hold one lock of the file at each use of it ('static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;'), make it '_Atomic' or 'const', or '_Thread_local' if each thread is to have its own}}
static int limit = 3;
static const char *const names[] = {"a", "b"};
static _Thread_local int depth;
static _Atomic int hits;
static struct {
  pthread_mutex_t lock;
  int value;
} locked = {PTHREAD_MUTEX_INITIALIZER, 0};
// (Threads read it; 'notReached' asks, when it runs, that none does.)
static int mainOnly;
// (The lock guards the pointer; what it points to is a local of 'main'.)
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct job {
  int n;
} *current; // expected-note {{a thread runs 'keep': the lock guards the pointer, but not what it points to, which is not its own: let the global own that ('WEAVEC_OWNED'), or keep a copy of what is read from it}}
static void *keep(void *WEAVEC_ESCAPES arg) {
  struct job *job = arg;
  pthread_mutex_lock(&lock);
  current = job; // expected-error {{'current' may be used by two threads at once, in 'keep'}}
  pthread_mutex_unlock(&lock);
  return NULL;
}

struct op {
  int (*run)(int);
};
static int twice(int x) {
  total += x; // expected-error {{'total' may be used by two threads at once, in 'twice' [weavec-safe:thread-share]}} expected-note@* {{'weavec explain thread-share' explains this rule}}
  return 2 * x;
}
static const struct op ops[] = {{twice}};
// (Of another type than the calls that threads make.)
static int notReached(long x) {
  mainOnly++;
  return (int)x;
}
static int byName(const void *a, const void *b) {
  (void)a;
  (void)b;
  return mainOnly;
}
static void *work(void *arg) {
  (void)arg;
  depth++;
  hits++;
  pthread_mutex_lock(&locked.lock);
  locked.value++;
  pthread_mutex_unlock(&locked.lock);
  for (int i = 0; i < limit; i++)
    printf("%s\n", names[i % 2]);
  char words[] = "a b";
  if (strtok(words, " ") != NULL) // expected-error {{'strtok' keeps a state of its own between calls, and two threads may call it at once, in 'work'}} expected-note {{use the form that is given its state}}
    ops[0].run(3);
  int sorted[2] = {2, 1};
  qsort(sorted, 2, sizeof sorted[0], byName);
  return NULL;
}
int main(void) {
  int (*f)(long) = notReached;
  pthread_t t;
  if (pthread_create(&t, NULL, work, NULL) != 0)
    return 1;
  pthread_join(t, NULL);
  struct job job = {1};
  if (pthread_create(&t, NULL, keep, &job) == 0)
    pthread_join(t, NULL);
  return f(2) + mainOnly;
}
