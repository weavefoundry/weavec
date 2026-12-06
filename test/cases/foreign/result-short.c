// RFC 0057 §6: a result arrives with the bound its contract declares and
// is believed no further than the memory shows: the library returns half
// of the block the contract states, and the program stops where the result
// arrives.
// FLAGS: -O2 -fweavec-safe
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>
#include <stdlib.h>

__attribute__((noinline)) static int last(size_t n, int honest) {
  char *WEAVEC_COUNTED_BY(n) WEAVEC_OWNED block = lib_block(n, honest); // TRAP: heap-buffer-overflow
  if (block == NULL)
    return -1;
  block[n - 1] = 5;
  int result = block[n - 1];
  free(block);
  return result;
}

int main(void) {
  printf("%d\n", last(32, 0));
  return 0;
}
