// RFC 0057 amendment 4: the twin of end-past.c: the end is the object's
// own, and the call goes to the library directly.
// CLEAN
// FLAGS: -O2 -fweavec-safe
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>

static char text[16];
static char other[16];

__attribute__((noinline)) static int fill(char *WEAVEC_COUNTED_BY(16) from, char *WEAVEC_COUNTED_BY(0) end) {
  return lib_fill_to(from, end);
}

int main(void) {
  printf("%d %d\n", fill(text, &text[16]), other[0]);
  return 0;
}
