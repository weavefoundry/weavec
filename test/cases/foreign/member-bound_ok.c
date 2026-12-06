// RFC 0057 §3.4: the twin of member-bound.c: the index is inside the count.
// CLEAN
// FLAGS: -O2 -fweavec-safe
// UNITS: Inputs/lib.c
#include "Inputs/contracts.h"
#include <stdio.h>
#include <stdlib.h>

__attribute__((noinline)) static int member(size_t n, size_t at) {
  struct lib_record record = {0};
  lib_record_make(&record, n);
  if (record.data == NULL)
    return -1;
  record.data[at] = 6;
  int result = record.data[at];
  free(record.data);
  record.data = NULL;
  return result;
}

int main(void) {
  printf("%d\n", member(8, 7));
  return 0;
}
