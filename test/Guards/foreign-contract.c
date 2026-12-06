// RFC 0057 §5: a call of a function with a declared contract is checked
// before it is made. A safe caller compares the bound it holds for each
// pointer argument with the bytes the contract gives the call's arguments
// (pointer-out-of-bounds), in a fast and in a checked build; a guarded
// caller guards the same bytes against the shadow; a count read through a
// pointer ('*out_len') is read when the call is made, and a bound that is
// an end ('WEAVEC_ENDED_BY') gives the bytes from the pointer to it. Each
// report names the contract.
// RUN: rm -rf %t && mkdir -p %t
// RUN: %weavec_cc -fno-weavec -O1 -c %S/Inputs/foreign-lib.c -o %t/lib.o
// RUN: %weavec_cc -O2 -g -fweavec-safe %s %t/lib.o -o %t/fast
// RUN: %weavec_cc -O2 -g -fweavec-safe -fweavec-safe-checks=full %s %t/lib.o -o %t/full
// RUN: %weavec_cc -O2 -g %s %t/lib.o -o %t/guarded
// RUN: %t/fast | FileCheck %s --check-prefix=OK
// RUN: %t/full | FileCheck %s --check-prefix=OK
// RUN: %t/guarded | FileCheck %s --check-prefix=OK
// RUN: not --crash %t/fast count 2>&1 | FileCheck %s --check-prefix=COUNT
// RUN: not --crash %t/full count 2>&1 | FileCheck %s --check-prefix=COUNT
// RUN: not --crash %t/guarded count 2>&1 | FileCheck %s --check-prefix=GUARDED
// RUN: not --crash %t/fast pointee 2>&1 | FileCheck %s --check-prefix=POINTEE
// RUN: not --crash %t/full pointee 2>&1 | FileCheck %s --check-prefix=POINTEE
// RUN: not --crash %t/guarded pointee 2>&1 | FileCheck %s --check-prefix=GUARDED-POINTEE
// RUN: not --crash %t/fast read 2>&1 | FileCheck %s --check-prefix=READ
// RUN: not --crash %t/guarded heap 2>&1 | FileCheck %s --check-prefix=GUARDED-HEAP
// RUN: not --crash %t/fast end 2>&1 | FileCheck %s --check-prefix=END
// RUN: not --crash %t/full end 2>&1 | FileCheck %s --check-prefix=END
// RUN: not --crash %t/guarded end 2>&1 | FileCheck %s --check-prefix=GUARDED-END
#include "Inputs/foreign-lib-contracts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fills(size_t n) {
  char buffer[16];
  return lib_fill(buffer, n) + buffer[0];
}

static int packs(unsigned long room) {
  unsigned char out[8];
  unsigned char in[32] = {1, 2, 3};
  unsigned long length = room;
  return lib_pack(out, &length, in, sizeof(in)) + (int)length + out[0];
}

static int reads(unsigned long n) {
  unsigned char out[64];
  unsigned char in[16] = {7};
  unsigned long length = sizeof(out);
  return lib_pack(out, &length, in, n) + out[0];
}

static int heap(size_t n) {
  char *WEAVEC_COUNTED_BY(24) WEAVEC_OWNED block = malloc(24);
  if (block == NULL)
    return 1;
  int result = lib_fill(block, n);
  free(block);
  return result;
}

// An end in another object: more bytes than the first has, or (when the
// other object lies before it) no range at all.
static char first[16];
static char second[16];

static int spans(int other) {
  return lib_fill_to(first, other ? &second[8] : &first[16]);
}

int main(int argc, char **argv) {
  const char *mode = argc > 1 ? argv[1] : "ok";
  if (strcmp(mode, "end") == 0)
    return spans(1);
  if (strcmp(mode, "count") == 0)
    return fills(17);
  if (strcmp(mode, "pointee") == 0)
    return packs(9);
  if (strcmp(mode, "read") == 0)
    return reads(17);
  if (strcmp(mode, "heap") == 0)
    return heap(25);
  printf("%d %d %d %d %zu %d\n", fills(16), packs(8), reads(16), heap(24),
         lib_measure("contract"), spans(0));
  return 0;
}
// OK: 136 9 7 24 8 16

// COUNT: weavec: pointer-out-of-bounds at {{.*}}foreign-contract.c:35:10: write of 17 bytes at 0x{{[0-9a-f]+}}
// COUNT: weavec: 0x{{[0-9a-f]+}} is 0 bytes inside the 16-byte bounds of the pointer at 0x{{[0-9a-f]+}}
// COUNT-NEXT: weavec: the contract is declared at {{.*}}foreign-lib-contracts.h:8:20
// COUNT-NEXT: weavec: summary: pointer-out-of-bounds at {{.*}}foreign-contract.c:{{[0-9]+}}:10 in

// The count is the integer 'length' holds when the call is made.
// POINTEE: weavec: pointer-out-of-bounds at {{.*}}foreign-contract.c:42:10: write of 9 bytes at 0x{{[0-9a-f]+}}
// POINTEE: weavec: 0x{{[0-9a-f]+}} is 0 bytes inside the 8-byte bounds of the pointer at 0x{{[0-9a-f]+}}
// POINTEE-NEXT: weavec: the contract is declared at {{.*}}foreign-lib-contracts.h:10:20

// READ: weavec: pointer-out-of-bounds at {{.*}}foreign-contract.c:49:10: read of 17 bytes at 0x{{[0-9a-f]+}}
// READ: weavec: the contract is declared at {{.*}}foreign-lib-contracts.h:10:20

// A guarded caller has no bound to compare: the bytes are guarded against
// the shadow, as a library call's are.
// GUARDED: weavec: stack-buffer-overflow at {{.*}}foreign-contract.c:35:10: write of 17 bytes at 0x{{[0-9a-f]+}}
// GUARDED: weavec: 0x{{[0-9a-f]+}} is 0 bytes inside 'buffer' (16 bytes
// GUARDED: weavec: the contract is declared at {{.*}}foreign-lib-contracts.h:8:20
// GUARDED-NEXT: weavec: summary: stack-buffer-overflow at {{.*}}foreign-contract.c:{{[0-9]+}}:10 in
// GUARDED-POINTEE: weavec: stack-buffer-overflow at {{.*}}foreign-contract.c:42:10: write of 9 bytes at 0x{{[0-9a-f]+}}
// GUARDED-POINTEE: weavec: the contract is declared at {{.*}}foreign-lib-contracts.h:10:20
// GUARDED-HEAP: weavec: heap-buffer-overflow at {{.*}}foreign-contract.c:56:16: write of 25 bytes at 0x{{[0-9a-f]+}}
// GUARDED-HEAP: weavec: 0x{{[0-9a-f]+}} is 0 bytes inside the 24-byte heap object
// GUARDED-HEAP: weavec: the contract is declared at {{.*}}foreign-lib-contracts.h:8:20

// END: weavec: pointer-out-of-bounds at {{.*}}foreign-contract.c:67:10: write of {{[0-9]+}} bytes at 0x{{[0-9a-f]+}}
// END: weavec: 0x{{[0-9a-f]+}} is 0 bytes inside the 16-byte bounds of the pointer at 0x{{[0-9a-f]+}}
// END-NEXT: weavec: the contract is declared at {{.*}}foreign-lib-contracts.h:17:20
// GUARDED-END: weavec: global-buffer-overflow at {{.*}}foreign-contract.c:{{[0-9]+}}:10: write of {{[0-9]+}} bytes at 0x{{[0-9a-f]+}}
// GUARDED-END: weavec: the contract is declared at {{.*}}foreign-lib-contracts.h:17:20
