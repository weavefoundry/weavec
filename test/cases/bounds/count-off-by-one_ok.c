// RFC 0056 §3: the twin of count-off-by-one.c: the loop stops at the count.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

__attribute__((noinline)) long total(const int *values, size_t count) {
  long sum = 0;
  for (size_t i = 0; i < count; i++)
    sum += values[i];
  return sum;
}

WEAVEC_GUARDED int main(void) {
  int *values = calloc(6, sizeof *values);
  if (values == NULL)
    return 1;
  printf("%ld\n", total(values, 6));
  free(values);
  return 0;
}
