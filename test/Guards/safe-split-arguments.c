// RFC 0056 amendment 51: where the ABI passes a struct in two registers (one
// of 16 bytes on x86-64), or in memory once the registers are used up, the
// parameters after it still have their bounds. RFC 0043 amendment 17: where
// the checker cannot tell how many arguments a parameter is, no argument is
// paired with a bound: a result counted by a parameter keeps its guards
// instead of empty bounds, and the function is not split into an entry and a
// body.
// RUN: %weavec_cc --target=x86_64-linux-gnu -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe -DMAIN %s -o %t
// RUN: %t && not --crash %t two 2>&1 | FileCheck %s --check-prefix=TWO
// RUN: not --crash %t memory 2>&1 | FileCheck %s --check-prefix=MEMORY
// RUN: not --crash %t floats 2>&1 | FileCheck %s --check-prefix=FLOATS
// RUN: not --crash %t mixed 2>&1 | FileCheck %s --check-prefix=MIXED
#include <weavec.h>

struct pair { long a, b; };
struct wide { long double a; };
struct three { float x, y, z; };
struct mixed { double d; union { int i; char c[5]; } u; };
typedef unsigned long size_t;

#ifndef MAIN
int *WEAVEC_COUNTED_BY(n) make(struct pair p, size_t n);
int *WEAVEC_COUNTED_BY(n) widen(struct wide w, size_t n);

// CHECK-LABEL: define {{.*}} @first(i64 {{.*}}, i64 {{.*}}, i64
// CHECK: call {{.*}} @__weavec_rt_bounds_fail(
// CHECK: ret
int first(struct pair p, size_t i) {
  int *q = make(p, 4);
  return q != 0 ? q[i] : 0;
}

// CHECK-LABEL: define {{.*}} @second{{.*}}(
// CHECK-NOT: __weavec_rt_bounds_fail
// CHECK: call {{.*}} @__weavec_rt_guard_jump(
// CHECK: ret
int second(size_t i) {
  struct wide w = {0};
  int *q = widen(w, 4);
  return q != 0 ? q[i] : 0;
}

// CHECK-DAG: define {{.*}} @pick.weavec.safe(i64 {{.*}}, i64 {{.*}}, ptr {{.*}}%a, i64
int pick(struct pair p, const int *WEAVEC_COUNTED_BY(n) a, size_t n) {
  return n > 1 && p.a > 0 ? a[1] : 0;
}

// CHECK-DAG: define {{.*}} @lost(
// CHECK-NOT: lost.weavec.safe
int lost(struct wide p, const int *WEAVEC_COUNTED_BY(n) a, size_t n) {
  return n > 1 && p.a > 0 ? a[1] : 0;
}
#else
#include <string.h>
__attribute__((noinline)) static int two(struct pair p, const int *WEAVEC_COUNTED_BY(n) a, size_t n) {
  // TWO: weavec: pointer-out-of-bounds at {{.*}}safe-split-arguments.c:[[#@LINE+2]]:
  // TWO: 0 bytes after the 16-byte bounds
  return a[p.a + p.b];
}
__attribute__((noinline)) static int memory(long r1, long r2, long r3, long r4, long r5, struct pair p,
                                            const int *WEAVEC_COUNTED_BY(n) a, size_t n) {
  // MEMORY: weavec: pointer-out-of-bounds at {{.*}}safe-split-arguments.c:[[#@LINE+1]]:
  return a[p.a + p.b + r1 + r2 + r3 + r4 + r5];
}
__attribute__((noinline)) static int floats(struct three t, const int *WEAVEC_COUNTED_BY(n) a, size_t n) {
  // FLOATS: weavec: pointer-out-of-bounds at {{.*}}safe-split-arguments.c:[[#@LINE+1]]:
  return a[(int)(t.x + t.y + t.z)];
}
__attribute__((noinline)) static int mix(struct mixed m, const int *WEAVEC_COUNTED_BY(n) a, size_t n) {
  // MIXED: weavec: pointer-out-of-bounds at {{.*}}safe-split-arguments.c:[[#@LINE+1]]:
  return a[(int)m.d + m.u.i];
}

int main(int argc, char **argv) {
  const int four[4] = {1, 2, 3, 4};
  const char *mode = argc > 1 ? argv[1] : "";
  int i = strcmp(mode, "two") == 0 ? 4 : 1;
  int sum = two((struct pair){i, 0}, four, 4);
  i = strcmp(mode, "memory") == 0 ? 4 : 1;
  sum += memory(0, 0, 0, 0, 0, (struct pair){0, i}, four, 4);
  i = strcmp(mode, "floats") == 0 ? 4 : 1;
  sum += floats((struct three){0, 0, (float)i}, four, 4);
  i = strcmp(mode, "mixed") == 0 ? 4 : 1;
  sum += mix((struct mixed){.d = 0, .u.i = i}, four, 4);
  return sum == 8 ? 0 : 1;
}
#endif
