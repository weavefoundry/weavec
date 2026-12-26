// A thread that `thrd_create` starts returns an `int`, and what it is lent is
// released after it ended (RFC 0067 §6). Darwin has no <threads.h>.
// UNSUPPORTED: host-darwin
// RUN: %weavec_cc -g -O2 -fweavec-safe %s -o %t -lpthread
// RUN: %t
// RUN: %weavec_cc -g -fweavec-safe -fweavec-safe-checks=full %s -o %t -lpthread
// RUN: %t
#include <stdatomic.h>
#include <threads.h>
#include <weavec.h>
struct stop {
  atomic_int asked;
};
static int work(void *arg) {
  struct stop *s = arg;
  while (s->asked == 0)
    thrd_yield();
  return 7;
}
int main(void) {
  struct stop local = {0};
  thrd_t thread;
  int result = 0;
  if (thrd_create(&thread, work, &local) != thrd_success)
    return 1;
  local.asked = 1;
  return thrd_join(thread, &result) != thrd_success || result != 7;
}
