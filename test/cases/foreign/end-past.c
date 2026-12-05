// RFC 0057 amendment 4: a contract's WEAVEC_ENDED_BY gives the bytes from
// the pointer to its end; safe code passes an end that lies in another
// object, and the span is compared with the bound before the library runs.
// FLAGS: -O2 -fweavec-safe
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>

static char text[16];
static char other[16];

__attribute__((noinline)) static int fill(char *WEAVEC_COUNTED_BY(16) from, char *WEAVEC_COUNTED_BY(0) end) {
  return lib_fill_to(from, end); // TRAP: pointer-out-of-bounds
}

int main(void) {
  printf("%d %d\n", fill(text, &other[8]), other[0]);
  return 0;
}
