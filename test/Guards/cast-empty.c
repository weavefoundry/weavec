// RFC 0054 amendment 28: a block of no bytes, which an allocator called
// through a pointer may return for 0, is converted to a pointer to a scalar;
// an access through it is compared with the bytes there are.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.fast 0 | FileCheck %s
// RUN: %t.full 0 | FileCheck %s
// RUN: not --crash %t.fast 0 read 2>&1 | FileCheck %s --check-prefix=READ
// RUN: not --crash %t.full 0 read 2>&1 | FileCheck %s --check-prefix=READ
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

static void *WEAVEC_OWNED (*allocate)(size_t size) = malloc;

int main(int argc, char **argv) {
  size_t n = argc > 1 ? (size_t)atoi(argv[1]) : 1;
  unsigned char *bytes = (unsigned char *)allocate(n);
  char **names = (char **)allocate(n * sizeof *names);
  if (bytes == NULL || names == NULL) {
    free(bytes);
    free(names);
    return 1;
  }
  // READ: weavec: {{.*}}-out-of-bounds at {{.*}}cast-empty.c:[[@LINE+2]]
  if (argc > 2)
    printf("%d\n", bytes[0]);
  puts("ok"); // CHECK: ok
  free(bytes);
  free(names);
  return 0;
}
