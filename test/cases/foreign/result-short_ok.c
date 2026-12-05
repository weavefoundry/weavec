// RFC 0057 §6: the twin of result-short.c: the block is what the contract
// states.
// CLEAN
// FLAGS: -O2 -fweavec-safe
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>
#include <stdlib.h>

__attribute__((noinline)) static int last(size_t n, int honest) {
  char *WEAVEC_COUNTED_BY(n) WEAVEC_OWNED block = lib_block(n, honest);
  if (block == NULL)
    return -1;
  block[n - 1] = 5;
  int result = block[n - 1];
  free(block);
  return result;
}

int main(void) {
  printf("%d\n", last(32, 1));
  return 0;
}
