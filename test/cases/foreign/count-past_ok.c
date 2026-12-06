// RFC 0057 §6: the twin of count-past.c: the count is the buffer's, and
// the call goes to the library directly.
// CLEAN
// FLAGS: -O2 -fweavec-safe
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>
#include <stdlib.h>

__attribute__((noinline)) static int fill(size_t n) {
  char *WEAVEC_COUNTED_BY(16) WEAVEC_OWNED text = calloc(16, 1);
  if (text == NULL)
    return -1;
  int written = lib_fill(text, n);
  free(text);
  return written;
}

int main(void) {
  printf("%d\n", fill(16));
  return 0;
}
