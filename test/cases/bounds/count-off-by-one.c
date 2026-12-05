// RFC 0056 §3: a pointer and its count with no declaration; the loop reads one
// element past the count, which is the end of the heap block.
// FLAGS: -O2 -fweavec-safe
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

__attribute__((noinline)) long total(const int *values, size_t count) {
  long sum = 0;
  for (size_t i = 0; i <= count; i++)
    sum += values[i]; // TRAP: pointer-out-of-bounds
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
