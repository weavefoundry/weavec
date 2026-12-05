// RFC 0057 §6: the twin of wrote-past.c: the library writes what its
// contract states, and the checked build finds the bytes after it as it
// left them.
// CLEAN
// FLAGS: -O2 -fweavec-safe -fweavec-safe-checks=full
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>
#include <stdlib.h>

__attribute__((noinline)) static int fill(size_t extra) {
  char *WEAVEC_COUNTED_BY(24) WEAVEC_OWNED text = calloc(24, 1);
  if (text == NULL)
    return -1;
  int written = lib_fill_past(text, 24, extra);
  free(text);
  return written;
}

int main(void) {
  printf("%d\n", fill(0));
  return 0;
}
