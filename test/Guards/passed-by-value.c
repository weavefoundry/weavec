// RFC 0035 amendment 15: a large structure that is passed by value is read by
// the call itself where the platform passes it in memory (x86-64), and the
// call reads it as any access of the program does: a released block, or one
// too small, stops the program before the call.
//
// RUN: rm -rf %t && mkdir %t
// RUN: %weavec_cc -O0 %s -o %t/guarded0
// RUN: %weavec_cc -O2 %s -o %t/guarded2
// RUN: %weavec_cc -O2 -x c++ %s -o %t/guarded.cxx
// RUN: %weavec_cc -O0 -DSAFE -fweavec-safe %s -o %t/safe0
// RUN: %weavec_cc -O2 -DSAFE -fweavec-safe %s -o %t/safe2
// RUN: %t/guarded0 | FileCheck --check-prefix=FINE %s
// RUN: %t/guarded2 | FileCheck --check-prefix=FINE %s
// RUN: %t/safe0 | FileCheck --check-prefix=SAFE %s
// RUN: %t/safe2 | FileCheck --check-prefix=SAFE %s
// RUN: not --crash %t/guarded0 released 2>&1 | FileCheck --check-prefix=FREED %s
// RUN: not --crash %t/guarded2 released 2>&1 | FileCheck --check-prefix=FREED %s
// RUN: not --crash %t/guarded.cxx released 2>&1 | FileCheck --check-prefix=FREED %s
// RUN: not --crash %t/guarded0 released small 2>&1 | FileCheck --check-prefix=SMALL %s
// RUN: not --crash %t/guarded2 released small 2>&1 | FileCheck --check-prefix=SMALL %s
// RUN: not --crash %t/safe0 past 2>&1 | FileCheck --check-prefix=PAST %s
// RUN: not --crash %t/safe2 past 2>&1 | FileCheck --check-prefix=PAST %s

#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct order {
  long amount[8];
};

__attribute__((noinline)) static long total(struct order order, int extra) {
  long sum = extra;
  for (int i = 0; i < 8; i++)
    sum += order.amount[i];
  order.amount[0] = 0;
  return sum;
}

#ifdef SAFE

__attribute__((noinline)) static long
totalOf(const struct order *WEAVEC_COUNTED_BY(count) orders, int count, int i) {
  return total(orders[i], 1);
}

int main(int argc, char *WEAVEC_NULL_TERMINATED *WEAVEC_COUNTED_BY(argc) argv) {
  (void)argv;
  struct order orders[3] = {{{1, 2}}, {{3, 4}}, {{5, 6}}};
  // SAFE: 12 8
  printf("%ld %ld\n", totalOf(orders, 3, 2), totalOf(orders, 3, 1));
  // PAST: weavec: {{pointer-out-of-bounds|index-out-of-bounds}} at {{.*}}passed-by-value.c:
  if (argc > 1)
    printf("%ld\n", totalOf(orders, 3, 2 + argc));
  return 0;
}

#else

__attribute__((noinline)) static long totalOf(struct order *order) {
  return total(*order, 1);
}

int main(int argc, char **argv) {
  (void)argv;
  struct order *order = (struct order *)calloc(1, sizeof *order);
  order->amount[2] = 11;
  // FINE: 12 12
  printf("%ld %ld\n", totalOf(order), totalOf(order));
  // FREED: weavec: heap-use-after-free at {{.*}}passed-by-value.c:{{.*}}: read of
  if (argc == 2) {
    free(order);
    printf("%ld\n", totalOf(order));
  }
  // SMALL: weavec: heap-buffer-overflow at {{.*}}passed-by-value.c:{{.*}}: read of
  if (argc == 3) {
    order = (struct order *)malloc(16);
    printf("%ld\n", totalOf(order));
  }
  return 0;
}

#endif
