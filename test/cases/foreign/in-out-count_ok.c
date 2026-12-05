// RFC 0057 §3.3: the twin of in-out-count.c: the count is the room the
// buffer has, and the library says how much it used.
// CLEAN
// FLAGS: -O2 -fweavec-safe
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>

__attribute__((noinline)) static unsigned long pack(unsigned long room) {
  unsigned char out[24];
  static const unsigned char in[32] = {1, 2, 3};
  unsigned long len = room;
  if (lib_pack(out, &len, in, sizeof(in)) != 0)
    return 0;
  return len + out[0];
}

int main(void) {
  printf("%lu\n", pack(24));
  return 0;
}
