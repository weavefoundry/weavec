// RFC 0056 amendment 29: a string call's limit is the member its argument is
// computed from; a `void *` converted to `char *` is no member, and its bytes
// run to the end of what the conversion found, not of one `char`.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.0
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.2
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.0 5 | FileCheck %s
// RUN: %t.2 5 | FileCheck %s
// RUN: %t.full 5 | FileCheck %s
// RUN: not --crash %t.0 4 2>&1 | FileCheck %s --check-prefix=SHORT
// RUN: not --crash %t.2 4 2>&1 | FileCheck %s --check-prefix=SHORT
// RUN: not --crash %t.full 4 2>&1 | FileCheck %s --check-prefix=SHORT
// CHECK: 1234
// CHECK: 1234
// SHORT-NOT: 1234
// SHORT: weavec: {{.*}}-overflow at {{.*}}converted-buffer.c:[[@LINE+17]]:{{[0-9]+}}: write of 5 bytes at
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

__attribute__((noinline)) static void *WEAVEC_OWNED allocate(size_t n) {
  void *p = malloc(n);
  if (p == NULL)
    exit(1);
  return p;
}

// The conversion where the pointer is assigned.
__attribute__((noinline)) static char *WEAVEC_OWNED copy(const char *s,
                                                         size_t n) {
  char *c = allocate(n);
  strcpy(c, s);
  return c;
}

// And in the call itself.
__attribute__((noinline)) static char *WEAVEC_OWNED copyInto(const char *s,
                                                             size_t n) {
  return strcpy((char *)allocate(n), s);
}

int main(int argc, char **argv) {
  const size_t n = argc > 1 ? (size_t)atoi(argv[1]) : 0;
  char *a = copy("1234", n);
  puts(a);
  free(a);
  char *b = copyInto("1234", n);
  puts(b);
  free(b);
}
