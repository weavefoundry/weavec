// RFC 0057 §6: what a foreign function returns arrives with the bound its
// contract declares, and is believed no further than the memory shows: a
// result, and a member the callee filled, whose block is smaller than the
// contract says stops where the result arrives, in a fast and in a checked
// build, and the report names the contract; a member the callee filled
// (WEAVEC_FOREIGN_FIELD) has the bound its contract gives it.
// RUN: rm -rf %t && mkdir -p %t
// RUN: %weavec_cc -fno-weavec -O1 -c %S/Inputs/foreign-lib.c -o %t/lib.o
// RUN: %weavec_cc -O2 -g -fweavec-safe %s %t/lib.o -o %t/fast
// RUN: %weavec_cc -O2 -g -fweavec-safe -fweavec-safe-checks=full %s %t/lib.o -o %t/full
// RUN: %t/fast | FileCheck %s --check-prefix=OK
// RUN: %t/full | FileCheck %s --check-prefix=OK
// RUN: not --crash %t/fast short 2>&1 | FileCheck %s --check-prefix=SHORT
// RUN: not --crash %t/full short 2>&1 | FileCheck %s --check-prefix=SHORT
// RUN: not --crash %t/fast member 2>&1 | FileCheck %s --check-prefix=MEMBER
#include "Inputs/foreign-lib-contracts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int last(size_t n, int honest) {
  char *WEAVEC_COUNTED_BY(n) WEAVEC_OWNED block = lib_block(n, honest);
  if (block == NULL)
    return -1;
  block[n - 1] = 5;
  int result = block[n - 1];
  free(block);
  return result;
}

static int member(size_t n, size_t at) {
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

int main(int argc, char **argv) {
  const char *mode = argc > 1 ? argv[1] : "ok";
  if (strcmp(mode, "short") == 0)
    return last(32, 0);
  if (strcmp(mode, "member") == 0)
    return member(8, 8);
  printf("%d %d\n", last(32, 1), member(8, 7));
  return 0;
}
// OK: 5 6

// The block is half of what the contract says: the result is checked
// against the memory as it arrives.
// SHORT: weavec: heap-buffer-overflow at {{.*}}foreign-result.c:22:51: read of 32 bytes at 0x{{[0-9a-f]+}}
// SHORT: weavec: 0x{{[0-9a-f]+}} is 0 bytes inside the 16-byte heap object at 0x{{[0-9a-f]+}}
// SHORT: weavec: the contract is declared at {{.*}}foreign-lib-contracts.h:13:56
// SHORT-NEXT: weavec: summary: heap-buffer-overflow at {{.*}}foreign-result.c:22:51 in

// MEMBER: weavec: pointer-out-of-bounds at {{.*}}foreign-result.c:36:19: write of 1 bytes at 0x{{[0-9a-f]+}}
// MEMBER-NEXT: {{^    #0 }}
// MEMBER: weavec: 0x{{[0-9a-f]+}} is 0 bytes after the 8-byte bounds of the pointer at 0x{{[0-9a-f]+}}
