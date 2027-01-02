// RFC 0067 amendment 28: a global that only the first thread uses needs no lock,
// in a function that other files may call too. If a thread of another file does,
// the link says so.
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe %s -o %t -lpthread
// RUN: %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -DLIB -c %s -o %t.lib.o
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -DUSER -c %s -o %t.user.o
// RUN: not %weavec_cc %t.lib.o %t.user.o -o %t.two -lpthread 2>&1 | FileCheck %s --check-prefix=LINK
#include <pthread.h>
#include <stdio.h>
#include <weavec.h>

void check(int ok);

#ifndef USER
static int checks;
void check(int ok) {
  checks++;
  if (!ok)
    puts("failed");
}
#endif

#ifndef LIB
static void *run(void *arg) {
  pthread_mutex_t *lock = arg;
  pthread_mutex_lock(lock);
  pthread_mutex_unlock(lock);
#ifdef USER
  check(1);
#endif
  return NULL;
}
int main(void) {
  pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
  pthread_t thread;
  pthread_mutex_lock(&lock);
  if (pthread_create(&thread, NULL, run, &lock) != 0)
    return 1;
  check(1);
  pthread_mutex_unlock(&lock);
  pthread_join(thread, NULL);
  // CHECK: fine
  puts("fine");
  return 0;
}
#endif
// LINK: 'checks'{{.*}}[weavec-safe:thread-share]
