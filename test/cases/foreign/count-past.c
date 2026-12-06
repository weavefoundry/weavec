// RFC 0057 §6: safe code passes a count one past the buffer it holds; the
// contract's count is compared with the bound before the library runs.
// FLAGS: -O2 -fweavec-safe
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>
#include <stdlib.h>

__attribute__((noinline)) static int fill(size_t n) {
  char *WEAVEC_COUNTED_BY(16) WEAVEC_OWNED text = calloc(16, 1);
  if (text == NULL)
    return -1;
  int written = lib_fill(text, n); // TRAP: pointer-out-of-bounds
  free(text);
  return written;
}

int main(void) {
  printf("%d\n", fill(17));
  return 0;
}
