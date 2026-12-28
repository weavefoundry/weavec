// RFC 0038 amendment 32: under a limit on the address space nothing says where a
// block of the heap ends, so that a pointer with no declared bound, and bytes
// that came as a 'void *', are not taken for one object.
//
// REQUIRES: host-linux
// UNSUPPORTED: sanitizer-address, sanitizer-thread, sanitizer-undefined
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s --check-prefix=RAN
// RUN: sh -c 'ulimit -v 4000000 && %t' 2>&1 | FileCheck %s
// CHECK: weavec: warning: the shadow memory could not be reserved
// CHECK: 100 300
// RAN: 100 300
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
__attribute__((noinline)) static size_t
take(void *WEAVEC_SIZED_BY(len) given, size_t len) {
  uint8_t *bytes = given;
  memset(bytes, 1, len);
  return len;
}
__attribute__((noinline)) static int last(const int *values, int n) {
  return values[n - 1];
}
int main(void) {
  uint8_t *bytes = calloc(100, 1);
  int *values = calloc(30, sizeof *values);
  if (bytes == NULL || values == NULL)
    abort();
  values[29] = 300;
  printf("%zu %d\n", take(bytes, 100), last(values, 30));
  free(bytes);
  free(values);
  return 0;
}
