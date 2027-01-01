// RFC 0054 amendment 28: a block of no bytes, which an allocator called
// through a pointer may return for 0, is converted to a pointer to a scalar;
// an access through it is compared with the bytes there are.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.fast 0 | FileCheck %s
// RUN: %t.full 0 | FileCheck %s
// RUN: not --crash %t.fast 0 read 2>&1 | FileCheck %s --check-prefix=READ
// RUN: not --crash %t.full 0 read 2>&1 | FileCheck %s --check-prefix=READ
//
// Amendment 58: and to a pointer to a struct, if the size is one that the call
// is given. A size that is written down is that of an object.
// RUN: %t.fast | FileCheck %s
// RUN: not --crash %t.fast 0 read more 2>&1 | FileCheck %s --check-prefix=STRUCT
// RUN: not --crash %t.full 0 read more 2>&1 | FileCheck %s --check-prefix=STRUCT
// RUN: not --crash %t.fast 0 read more small 2>&1 | FileCheck %s --check-prefix=SMALL
// RUN: not --crash %t.full 0 read more small 2>&1 | FileCheck %s --check-prefix=SMALL
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

static void *WEAVEC_OWNED (*allocate)(size_t size) = malloc;

struct item {
  long kind;
  char *name;
};
__attribute__((noinline)) static void *WEAVEC_OWNED WEAVEC_SIZED_BY(size)
    make(size_t size) {
  void *p = malloc(size);
  if (p == NULL && size != 0)
    abort();
  return p;
}

int main(int argc, char **argv) {
  size_t n = argc > 1 ? (size_t)atoi(argv[1]) : 1;
  unsigned char *bytes = (unsigned char *)allocate(n);
  char **names = (char **)allocate(n * sizeof *names);
  if (bytes == NULL || names == NULL) {
    free(bytes);
    free(names);
    return 1;
  }
  struct item *items = make(n * sizeof *items);
  for (size_t i = 0; i < n; i++)
    items[i].kind = (long)i;
  if (argc > 4) {
    // SMALL: weavec: bad-cast at {{.*}}cast-empty.c:[[@LINE+1]]
    struct item *small = make(8);
    small->kind = 1;
    free(small);
  }
  // STRUCT: weavec: {{.*}}-out-of-bounds at {{.*}}cast-empty.c:[[@LINE+2]]
  if (argc > 3)
    printf("%ld\n", items[0].kind);
  free(items);
  // READ: weavec: {{.*}}-out-of-bounds at {{.*}}cast-empty.c:[[@LINE+2]]
  if (argc > 2)
    printf("%d\n", bytes[0]);
  puts("ok"); // CHECK: ok
  free(bytes);
  free(names);
  return 0;
}
