// RFC 0041 amendment 49: a condition in its one form is true when it was, runs
// what it ran, in its order, and the code that is made still knows which way is
// likely.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: %weavec_cxx -x c++ -std=c++20 -O2 -fweavec-safe %s -o %t.cxx && %t.cxx | FileCheck %s
// RUN: %weavec_cc -O1 -fweavec-safe -Xclang -disable-llvm-passes -S -emit-llvm %s -o - | FileCheck %s --check-prefix=IR
// RUN: %weavec_cxx -x c++ -std=c++20 -O1 -fweavec-safe -Xclang -disable-llvm-passes -S -emit-llvm %s -o - | FileCheck %s --check-prefix=IR
#include <stdio.h>
#define unlikely(x) __builtin_expect(!!(x), 0)
#define likely(x) __builtin_expect(!!(x), 1)
#ifdef __cplusplus
thread_local
#endif
static int calls;
static int ran(int value) {
  calls++;
  return value;
}
// IR-LABEL: define {{.*}}first
// IR: call i64 @llvm.expect.i64(i64 %{{.*}}, i64 1)
int first(const int *p) {
  if (unlikely(!p))
    return -1;
  return *p;
}
// IR-LABEL: define {{.*}}second
// IR: call i64 @llvm.expect.i64(i64 %{{.*}}, i64 0)
// IR: call i64 @llvm.expect.i64(i64 %{{.*}}, i64 0)
int second(int n) {
  int sum = 0;
  while (likely(n > 0))
    sum += n--;
  return likely(sum != 0) ? sum : 7;
}
static void table(int a, int b) {
  int r = 0;
  calls = 0;
  if (!(ran(a) && ran(b)))
    r |= 1;
  if (!(ran(a) || ran(b)))
    r |= 2;
  if (unlikely(!(ran(a) && !ran(b))))
    r |= 4;
  if ((ran(a) && ran(b)) == 0)
    r |= 8;
  if (!!(ran(a) || !(ran(b) && ran(a))))
    r |= 16;
  r |= !(ran(a) && ran(b)) ? 32 : 64;
  r |= (!(ran(a) || !ran(b)) && ran(1)) << 8;
  if (__builtin_expect(ran(a) != 0, 0) != 0)
    r |= 512;
  if (__builtin_expect(ran(a), 1) == 0)
    r |= 1024;
  printf("%d%d %d %d\n", a, b, r, calls);
}
int main(void) {
  // CHECK: 00 1087 12
  // CHECK-NEXT: 01 1341 14
  // CHECK-NEXT: 10 569 13
  // CHECK-NEXT: 11 596 13
  for (int a = 0; a < 2; a++)
    for (int b = 0; b < 2; b++)
      table(a, b);
  const double numbers[] = {0, 0.5, -1};
  // CHECK-NEXT: 211
  for (int i = 0; i < 3; i++)
    printf("%d", unlikely(numbers[i]) ? 1 : 2);
  printf("\n");
  const long long wide[] = {0, 1, 1LL << 32, -1};
  // CHECK-NEXT: .ab.a.ab
  for (int i = 0; i < 4; i++) {
    if (unlikely(wide[i]))
      printf("a");
    if (!(!(int)wide[i]))
      printf("b");
    printf("%s", i < 3 ? "." : "\n");
  }
  const int three = 3;
  // CHECK-NEXT: -1 3 7 6
  printf("%d %d %d %d\n", first(0), first(&three), second(0), second(3));
}
