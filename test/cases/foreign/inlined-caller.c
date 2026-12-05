// RFC 0057 §8: a watched call inside a function that is inlined at two
// places, whose paths the optimizer joins, is still the call the report
// names when the library writes past what its contract gives.
// FLAGS: -O2 -fweavec-safe -fweavec-safe-checks=full
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>

__attribute__((always_inline)) static inline int put(char *WEAVEC_COUNTED_BY(n) out, size_t n, int both,
                                                     size_t extra) {
  int written = 0;
  if (both)
    written += lib_fill_past(out, n, 0);
  written += lib_fill_past(out, n, extra); // TRAP: foreign-overflow
  return written;
}

__attribute__((noinline)) static int fill(int both, size_t extra) {
  char text[16];
  char more[16];
  int written = put(text, sizeof(text), both, 0);
  if (both)
    written += put(more, sizeof(more), 0, extra);
  else
    written += put(text, sizeof(text), 1, extra);
  return written + text[0];
}

int main(int argc, char **argv) {
  (void)argv;
  printf("%d %d\n", fill(argc > 1, 0), fill(argc == 1, 1));
  return 0;
}
