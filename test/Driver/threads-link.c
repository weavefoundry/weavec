// RFC 0067 §7: a thread that one file starts reaches a global of another. The
// link and `weavec check` say so.
// RUN: rm -rf %t && split-file %s %t && cd %t
// RUN: %weavec_cc -O1 -fweavec-safe -c a.c -o a.o
// RUN: %weavec_cc -O1 -fweavec-safe -c b.c -o b.o
// RUN: not %weavec_cc a.o b.o -o prog -lpthread 2>&1 | FileCheck %s
// RUN: env WEAVEC_CACHE_DIR=%t/cache not %weavec check a.c b.c 2>&1 | FileCheck %s
// RUN: %weavec_cc -O1 -fweavec-safe -DATOMIC -c b.c -o b.o
// RUN: %weavec_cc a.o b.o -o prog -lpthread
// RUN: ./prog
// CHECK: 'count' may be used by two threads at once, in 'deep' [weavec-safe:thread-share]
// CHECK: note: used here
// CHECK: a.c:12:7: note: a thread that is started here runs 'work', which reaches it
//--- a.c
#include <pthread.h>
#include <weavec.h>
extern void other(void (*then)(int));
static void done(int n) { (void)n; }
static void *work(void *arg) {
  (void)arg;
  other(done);
  return NULL;
}
int main(void) {
  pthread_t t;
  if (pthread_create(&t, NULL, work, NULL) != 0)
    return 1;
  return pthread_join(t, NULL);
}
//--- b.c
#include <weavec.h>
#ifdef ATOMIC
_Atomic
#endif
int count;
int onlyHere;
void unused(void) { onlyHere++; }
void deep(void) { count++; }
void other(void (*then)(int)) {
  deep();
  then(1);
}
