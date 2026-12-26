// RUN: %weavec_cc -std=gnu17 -O2 %s -o %t && not --crash %t 2>&1 | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t.safe && not --crash %t.safe 2>&1 | FileCheck %s --check-prefix=SAFE
//
// RFC 0057 amendment 26: a pointer that a request of `ioctl` writes through is
// checked where the call is made, as an argument of any other function is.

#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>

int main(int argc, char **argv) {
  (void)argv;
  int ends[2];
  if (pipe(ends) != 0 || write(ends[1], "abc", 3) != 3)
    return 1;
  int waiting = 0;
  if (ioctl(ends[0], FIONREAD, &waiting) != 0)
    return 1;
  fprintf(stderr, "%d waiting\n", waiting);
  // CHECK: 3 waiting
  // SAFE: 3 waiting
  int *counts = (int *)calloc(4, sizeof *counts);
  if (counts == NULL)
    return 1;
  // CHECK: weavec: heap-buffer-overflow at {{.*}}: write of 4 bytes
  // SAFE: weavec: pointer-out-of-bounds
  if (ioctl(ends[0], FIONREAD, &counts[argc * 4]) == 0)
    fprintf(stderr, "stored\n");
  // CHECK-NOT: stored
  // SAFE-NOT: stored
  free(counts);
  return 0;
}
