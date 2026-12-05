// RFC 0056 §3: a pointer stepped backward from the start of the array it was
// given.
// FLAGS: -O2 -fweavec-safe
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

__attribute__((noinline)) int before(const int *cursor, size_t back) {
  return *(cursor - back); // TRAP: pointer-out-of-bounds
}

WEAVEC_GUARDED int main(void) {
  int *values = calloc(4, sizeof *values);
  if (values == NULL)
    return 1;
  printf("%d\n", before(values + 2, 3));
  free(values);
  return 0;
}
