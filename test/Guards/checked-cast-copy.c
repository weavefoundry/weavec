// RFC 0054 amendment 22: a library call writes to all the bytes the runtime
// found at a checked conversion, not to one object of the type: a string
// copied into a block a `void *` wrapper of `malloc` gave.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.plain
// RUN: %t.fast hello | FileCheck %s
// RUN: %t.full hello | FileCheck %s
// RUN: %t.plain hello | FileCheck %s
// RUN: not --crash %t.fast hello,world 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: not --crash %t.full hello,world 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: not --crash %t.plain hello,world 2>&1 | FileCheck %s --check-prefix=PAST
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

__attribute__((noinline)) static void *WEAVEC_OWNED WEAVEC_SIZED_BY(n) xmalloc(size_t n) {
  void *v = malloc(n);
  if (v == NULL)
    exit(1);
  return v;
}

int main(int argc, char **argv) {
  if (argc < 2)
    return 1;
  char *p = xmalloc(6);
  // PAST: weavec: {{intra-object-overflow|pointer-out-of-bounds|heap-buffer-overflow}} at {{.*}}checked-cast-copy.c:[[@LINE+1]]:
  strcpy(p, argv[1]);
  // CHECK: hello
  puts(p);
  free(p);
  return 0;
}
