// RFC 0042 amendment 42: a pointer and its count, stored one after the other in
// one element of an array, are compared as a pair: the count may be larger than
// the one before, and may not be larger than the block.
//
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t 8 && not --crash %t 9 2>&1 | FileCheck %s
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t && %t 8 && not --crash %t 9 2>&1 | FileCheck %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct part {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(len) data;
  size_t len;
};
__attribute__((noinline)) static void
set(struct part *WEAVEC_COUNTED_BY(n) parts, int n, int i, size_t len) {
  if (i < 0 || i >= n || parts[i].data != NULL)
    return;
  char *copy = calloc(8, 1);
  if (copy == NULL)
    abort();
  parts[i].data = copy;
  // CHECK: weavec: bounds-conversion at {{.*}}element-pairs.c:[[@LINE+1]]:{{.*}} needs 9 bytes
  parts[i].len = len;
}
int main(int argc, char **argv) {
  if (argc < 2)
    return 1;
  struct part parts[3];
  memset(parts, 0, sizeof parts);
  for (int i = 0; i < 3; ++i)
    set(parts, 3, i, (size_t)atoi(argv[1]));
  int sum = 0;
  for (int i = 0; i < 3; ++i) {
    for (size_t j = 0; j < parts[i].len; ++j)
      sum += parts[i].data[j];
    free(parts[i].data);
    parts[i].data = NULL;
    parts[i].len = 0;
  }
  return sum;
}
