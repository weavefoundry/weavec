// C11's threads and locks, by the same rules as POSIX's (RFC 0067). Darwin has
// no <threads.h>.
// UNSUPPORTED: host-darwin
// RUN: %weavec_cc -fweavec-safe -Xclang -verify -c %s -o %t.o
#include <stdio.h>
#include <stdlib.h>
#include <threads.h>
#include <weavec.h>

struct counter {
  mtx_t lock;
  long value;
};
long next(struct counter *c) {
  mtx_lock(&c->lock);
  long value = ++c->value;
  mtx_unlock(&c->lock);
  return value;
}
long bare(struct counter *c) {
  return c->value; // expected-error {{'c->value' is used and 'c->lock' is not held here}} expected-note {{take 'c->lock' before this}}
}

static once_flag made = ONCE_FLAG_INIT;
static int squares[8];
static void fill(void) {
  for (int i = 0; i < 8; i++)
    squares[i] = i * i;
}

struct sum {
  long total;
};
static int add(void *given) {
  struct sum *sum = given;
  call_once(&made, fill);
  for (int i = 0; i < 8; i++)
    sum->total += squares[i];
  return 0;
}
long joined(void) {
  struct sum sum = {0};
  thrd_t thread;
  if (thrd_create(&thread, add, &sum) != thrd_success)
    return 0;
  thrd_join(thread, NULL);
  return sum.total;
}
long early(void) {
  struct sum sum = {0};
  thrd_t thread;
  if (thrd_create(&thread, add, &sum) != thrd_success) // expected-note {{it was lent to the thread that was started here: join the thread before this}}
    return 0;
  const long total = sum.total; // expected-error {{'sum' is used while a thread still has it [weavec-safe:thread-lent]}}
  thrd_join(thread, NULL);
  return total;
}
// expected-note@* 1+ {{explains this rule}}
