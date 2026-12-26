// RFC 0067 amendment 24: a local that is the address of an element, and stays
// it, is the element: `struct task *t = &tasks[i];`.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <pthread.h>
#include <weavec.h>

struct task {
  pthread_t thread;
  int in, out;
};
static void *run(void *given) {
  struct task *t = given;
  t->out = t->in * 2;
  return NULL;
}

int all(void) {
  struct task tasks[8];
  int started = 0;
  int sum = 0;
  for (; started < 8; started++) {
    struct task *t = &tasks[started];
    *t = (struct task){.in = started};
    if (pthread_create(&t->thread, NULL, run, t) != 0)
      break;
  }
  for (int i = 0; i < started; i++) {
    struct task *t = tasks + i;
    pthread_join(t->thread, NULL);
    sum += t->out;
  }
  return sum;
}

int early(void) {
  struct task tasks[8];
  int started = 0;
  int sum = 0;
  for (; started < 8; started++) {
    struct task *t = &tasks[started];
    *t = (struct task){.in = started};
    if (pthread_create(&t->thread, NULL, run, t) != 0)
      break;
    sum += t->out; // expected-error {{'t' is used while a thread still has it [weavec-safe:thread-lent]}}
  }
  for (int i = 0; i < started; i++) {
    struct task *t = &tasks[i];
    sum += t->out; // expected-error {{'t' is used while a thread still has it [weavec-safe:thread-lent]}}
    pthread_join(t->thread, NULL);
  }
  return sum;
}
