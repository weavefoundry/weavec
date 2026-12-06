// RFC 0057 §5: the twin of guarded-caller.c: the count is the buffer's.
// CLEAN
// FLAGS: -O2
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>

__attribute__((noinline)) static int fill(size_t n) {
  char text[16];
  int written = lib_fill(text, n);
  return written + text[0];
}

int main(void) {
  printf("%d\n", fill(16));
  return 0;
}
