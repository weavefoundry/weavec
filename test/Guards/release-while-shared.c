// RFC 0067 §6: an object is released while a thread that was started with it
// still runs. The rules follow it in safe code; code that is not safe is
// stopped when it does it.
// RUN: %weavec_cc -g -O2 -fweavec-safe %s -o %t -lpthread
// RUN: %t
// RUN: not --crash %t x 2>&1 | FileCheck %s
// RUN: %weavec_cc -g -fweavec-safe -fweavec-safe-checks=full %s -o %t -lpthread
// RUN: %t
// RUN: not --crash %t x 2>&1 | FileCheck %s
// CHECK: weavec: release-while-shared at {{.*}}release-while-shared.c:[[@LINE+15]]:47: free of 0x{{[0-9a-f]+}}: a thread that was started with it still runs
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <threads.h>
#include <weavec.h>
struct stop {
  atomic_int asked;
};
static void *work(void *arg) {
  struct stop *s = arg;
  while (s->asked == 0)
    thrd_yield();
  return NULL;
}
WEAVEC_UNSAFE static void drop(void *block) { free(block); }
static int work11(void *arg) { return work(arg) == NULL ? 7 : 1; }
int main(int argc, char **argv) {
  (void)argv;
  // (C11's threads are the same.)
  struct stop local = {0};
  thrd_t u;
  int result = 0;
  if (thrd_create(&u, work11, &local) != thrd_success)
    return 1;
  local.asked = 1;
  if (thrd_join(u, &result) != thrd_success || result != 7)
    return 2;
  struct stop *s = calloc(1, sizeof *s);
  if (s == NULL)
    return 1;
  pthread_t t;
  if (pthread_create(&t, NULL, work, s) != 0) {
    free(s);
    return 1;
  }
  if (argc > 1)
    drop(s);
  s->asked = 1;
  pthread_join(t, NULL);
  free(s);
  return 0;
}
