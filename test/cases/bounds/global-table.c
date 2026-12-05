// RFC 0056 §3: a global table reached through a pointer parameter and indexed
// past its end: the bound is the global's extent.
// FLAGS: -O2 -fweavec-safe
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

static const short days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

__attribute__((noinline)) int lookup(const short *table, int month) {
  return table[month]; // TRAP: pointer-out-of-bounds
}

WEAVEC_GUARDED int main(int argc, char **argv) {
  (void)argv;
  printf("%d\n", lookup(days, argc + 11));
  return 0;
}
