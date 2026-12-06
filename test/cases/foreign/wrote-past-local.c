// RFC 0057 §6: as wrote-past.c for a local: the library writes past the 16
// bytes its contract gives the argument, into the frame's redzone.
// FLAGS: -O2 -fweavec-safe -fweavec-safe-checks=full
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>

__attribute__((noinline)) static int fill(size_t extra) {
  char text[16];
  int written = lib_fill_past(text, sizeof(text), extra); // TRAP: foreign-overflow
  return written + text[0];
}

int main(void) {
  printf("%d\n", fill(1));
  return 0;
}
