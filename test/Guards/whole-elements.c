// RFC 0056 amendment 64: an element past the end is reported at the first
// member read; a block shorter than its struct is read at its start.
// RUN: %weavec_cc -std=gnu17 -Wno-alloc-size -g -O2 -fweavec-safe %s -o %t
// RUN: not --crash %t 2>%t.err | FileCheck %s --check-prefix=OUT
// RUN: FileCheck %s <%t.err
// RUN: %weavec_cc -std=gnu17 -Wno-alloc-size -g -O0 -fweavec-safe %s -o %t
// RUN: not --crash %t 2>%t.err | FileCheck %s --check-prefix=OUT
// RUN: FileCheck %s <%t.err
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct body {
  double x, y, z, mass;
};

__attribute__((noinline)) static double sum(const struct body *b, int from,
                                            int n) {
  double s = 0;
  for (int i = from; i < n; i++)
    s += b[i].mass * // CHECK: weavec: pointer-out-of-bounds at {{.*}}.c:[[#@LINE]]:{{.*}}read of 8 bytes
         (b[i].x + b[i].y + b[i].z);
  return s;
}

struct text {
  int length;
  char bytes[60];
};

int main(void) {
  struct text *t = malloc(offsetof(struct text, bytes) + 3);
  struct body *b = calloc(20, sizeof *b);
  if (t == NULL || b == NULL)
    abort();
  t->length = 3;
  memcpy(t->bytes, "abc", 3);
  // OUT: c 0
  printf("%c %g\n", t->bytes[t->length - 1], sum(b, 0, 20) + sum(b, 19, 20));
  fflush(stdout);
  printf("%g\n", sum(b, 3, 21));
  free(t);
  free(b);
  return 0;
}
