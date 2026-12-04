// RFC 0056 §3: the twin of global-table.c: the index is the last element.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

static const short days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

__attribute__((noinline)) int lookup(const short *table, int month) {
  return table[month];
}

WEAVEC_GUARDED int main(int argc, char **argv) {
  (void)argv;
  printf("%d\n", lookup(days, argc + 10));
  return 0;
}
