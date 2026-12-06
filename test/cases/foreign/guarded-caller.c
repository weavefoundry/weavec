// RFC 0057 §5: a guarded function's call through a contract is guarded as
// a library call is: the range the contract states is tested against the
// shadow before the library runs.
// FLAGS: -O2
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>

__attribute__((noinline)) static int fill(size_t n) {
  char text[16];
  int written = lib_fill(text, n); // TRAP: stack-buffer-overflow
  return written + text[0];
}

int main(void) {
  printf("%d\n", fill(17));
  return 0;
}
