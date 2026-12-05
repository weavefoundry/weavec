// RFC 0057 §6: the twin of wrote-past-local.c: nothing past the 16 bytes.
// CLEAN
// FLAGS: -O2 -fweavec-safe -fweavec-safe-checks=full
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>

__attribute__((noinline)) static int fill(size_t extra) {
  char text[16];
  int written = lib_fill_past(text, sizeof(text), extra);
  return written + text[0];
}

int main(void) {
  printf("%d\n", fill(0));
  return 0;
}
