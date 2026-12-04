// RFC 0056 §3: the twin of range-end.c: the loop stops before the end.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct range { const int *begin; const int *end; };

__attribute__((noinline)) long sum(const struct range *range) {
  long total = 0;
  size_t count = (size_t)(range->end - range->begin);
  for (size_t i = 0; i < count; i++)
    total += range->begin[i];
  return total;
}

WEAVEC_GUARDED int main(void) {
  int *values = calloc(5, sizeof *values);
  if (values == NULL)
    return 1;
  struct range range = {values, values + 5};
  printf("%ld\n", sum(&range));
  free(values);
  return 0;
}
