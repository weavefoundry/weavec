// RFC 0057 §3.4: a member of the library's struct has the bound its
// contract gives it (WEAVEC_FOREIGN_FIELD); an index at the count stops.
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
  record.data[at] = 6; // TRAP: pointer-out-of-bounds
  int result = record.data[at];
  free(record.data);
  record.data = NULL;
  return result;
}

int main(void) {
  printf("%d\n", member(8, 8));
  return 0;
}
