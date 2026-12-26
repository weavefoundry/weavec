// RFC 0067 §5: the start and the join of a thread are found where the C
// library's header gives them an assembler name, as macOS's does.
//
// RUN: split-file %s %t
// RUN: %weavec_cc -target arm64-apple-macosx14 -isystem %t/system -fweavec-safe -O1 -S -emit-llvm %t/main.c -o - | FileCheck %t/main.c
//--- system/pthread.h
typedef struct _opaque_pthread_t {
  long sig;
} *pthread_t;
typedef struct _opaque_pthread_attr_t pthread_attr_t;
int pthread_create(pthread_t *restrict, const pthread_attr_t *restrict,
                   void *(*)(void *), void *restrict);
int pthread_join(pthread_t, void **) __asm("_pthread_join");
//--- main.c
#include <pthread.h>
#include <weavec.h>
struct part {
  int *WEAVEC_BORROWED at;
};
static void *add(void *given) {
  struct part *part = given;
  part->at[0]++;
  return 0;
}
int main(void) {
  int sum = 0;
  struct part part = {&sum};
  pthread_t thread;
  // CHECK: call void @__weavec_rt_lend(
  // CHECK: call i32 @pthread_create(
  // CHECK: call void @__weavec_rt_lent(
  if (pthread_create(&thread, 0, add, &part))
    return 1;
  // CHECK: call i32 @"\01_pthread_join"(
  // CHECK: call void @__weavec_rt_joined(
  pthread_join(thread, 0);
  return sum;
}
