// RFC 0057 §6: a contract that is wrong. The library writes four bytes
// past the count its contract states; a checked build watches the bytes
// after what the contract gives and stops when the call returns.
// FLAGS: -O2 -fweavec-safe -fweavec-safe-checks=full
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>
#include <stdlib.h>

__attribute__((noinline)) static int fill(size_t extra) {
  char *WEAVEC_COUNTED_BY(24) WEAVEC_OWNED text = calloc(24, 1);
  if (text == NULL)
    return -1;
  int written = lib_fill_past(text, 24, extra); // TRAP: foreign-overflow
  free(text);
  return written;
}

int main(void) {
  printf("%d\n", fill(4));
  return 0;
}
