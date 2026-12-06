// RFC 0057 §3.3: a count the library reads and writes through a pointer
// (`WEAVEC_COUNTED_BY(*out_len)`): what it holds at the call is compared
// with the buffer's bound, here 8 bytes more than the buffer.
// FLAGS: -O2 -fweavec-safe
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>

__attribute__((noinline)) static unsigned long pack(unsigned long room) {
  unsigned char out[24];
  static const unsigned char in[32] = {1, 2, 3};
  unsigned long len = room;
  if (lib_pack(out, &len, in, sizeof(in)) != 0) // TRAP: pointer-out-of-bounds
    return 0;
  return len + out[0];
}

int main(void) {
  printf("%lu\n", pack(32));
  return 0;
}
