// RFC 0056 §6: a caller passes a row of a matrix to one call and all of the
// matrix to the next. Both begin at the same address, and once the function is
// inlined twice, each is compared with what its caller held.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: not --crash %t past 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.0 && %t.0 | FileCheck %s
// RUN: not --crash %t.0 past 2>&1 | FileCheck %s --check-prefix=PAST
#include <stdio.h>

struct matrix {
  double at[3][3];
};

static double sum(const double *v, int n) {
  double total = 0;
  for (int i = 0; i < n; i++)
    // PAST: weavec: pointer-out-of-bounds at {{.*}}held-rows.c:[[@LINE+1]]
    total += v[i];
  return total;
}

int main(int argc, char **argv) {
  (void)argv;
  struct matrix m = {{{1, 2, 3}, {4, 5, 6}, {7, 8, 9}}};
  // CHECK: 6 45 45 24
  double row = sum(m.at[0], argc > 1 ? 4 : 3);
  double all = sum(&m.at[0][0], 9);
  printf("%g %g %g ", row, all, sum(*m.at, 3) + sum(m.at[1], 3) + sum(m.at[2], 3));
  printf("%g\n", sum(m.at[2], 3));
  return 0;
}
