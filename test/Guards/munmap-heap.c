// RFC 0043 amendment 54: 'munmap' takes no memory of the heap away.
// RUN: %weavec_cc -O1 %s -o %t
// RUN: not --crash %t 2>&1 | FileCheck %s
// RUN: not --crash %t 1 2>&1 | FileCheck %s
#include <stdlib.h>
#include <sys/mman.h>

int main(int argc, char **argv) {
  (void)argv;
  char *block = aligned_alloc(4096, 8192);
  if (!block)
    return 1;
  // CHECK: weavec: invalid-free at {{.*}}munmap-heap.c:[[@LINE+1]]:{{[0-9]+}}: munmap of 0x{{[0-9a-f]+}}: memory of the heap
  return munmap(argc > 1 ? block + 4096 : block, 4096);
}
