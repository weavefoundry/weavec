// RFC 0041 amendment 38: a count that an enumerator says is compared when the
// program runs.
// RUN: %weavec_cc -fweavec-safe -O0 %s -o %t.O0
// RUN: %weavec_cc -fweavec-safe -O2 %s -o %t.O2
// RUN: %t.O0 16 | FileCheck %s --check-prefix=OK
// RUN: %t.O2 16 | FileCheck %s --check-prefix=OK
// RUN: not --crash %t.O0 17 2>&1 | FileCheck %s
// RUN: not --crash %t.O2 17 2>&1 | FileCheck %s
// OK: 0
// CHECK: weavec: pointer-out-of-bounds at {{.*}}counted-by-enumerator.c:
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
enum { BLOCK = 16 };
struct buffer {
  unsigned char *WEAVEC_OWNED WEAVEC_COUNTED_BY(BLOCK) at;
};
__attribute__((noinline)) static unsigned
sum(const unsigned char *WEAVEC_COUNTED_BY(BLOCK) at, int n) {
  unsigned total = 0;
  for (int i = 0; i < n; i++)
    total += at[i];
  return total;
}
int main(int argc, char **argv) {
  struct buffer b = {calloc(BLOCK * 2, 1)};
  if (!b.at)
    return 1;
  printf("%u\n", sum(b.at, argc > 1 ? atoi(argv[1]) : 0));
  free(b.at);
  return 0;
}
