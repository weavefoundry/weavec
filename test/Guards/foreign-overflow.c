// RFC 0057 §5.3: in a checked build (and under -fweavec-checks=verify) a
// call by contract is monitored: the bytes after each argument the
// contract says is written are watched across the call, and a callee that
// wrote past what its contract gives it stops the program when it returns,
// with the function, the argument, the contract and the object. What a
// contract the program declares says is only read is watched too: its
// `const` may be wrong. A fast build does not monitor (the call is made
// directly), and a callee that keeps its contract changes nothing.
// RUN: rm -rf %t && mkdir -p %t
// RUN: %weavec_cc -fno-weavec -O1 -c %S/Inputs/foreign-lib.c -o %t/lib.o
// RUN: %weavec_cc -O2 -g -fweavec-safe -fweavec-safe-checks=full %s %t/lib.o -o %t/full
// RUN: %weavec_cc -O0 -g -fweavec-safe %s %t/lib.o -o %t/debug
// RUN: %weavec_cc -O2 -g -fweavec-checks=verify %s %t/lib.o -o %t/verify
// RUN: %weavec_cc -O2 -g -fweavec-safe %s %t/lib.o -o %t/fast
// RUN: %t/full | FileCheck %s --check-prefix=OK
// RUN: %t/debug | FileCheck %s --check-prefix=OK
// RUN: %t/verify | FileCheck %s --check-prefix=OK
// RUN: %t/fast | FileCheck %s --check-prefix=OK
// RUN: not --crash %t/full stack 2>&1 | FileCheck %s --check-prefix=STACK
// RUN: not --crash %t/debug stack 2>&1 | FileCheck %s --check-prefix=STACK
// RUN: not --crash %t/verify stack 2>&1 | FileCheck %s --check-prefix=STACK
// RUN: not --crash %t/full heap 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t/verify heap 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t/full const 2>&1 | FileCheck %s --check-prefix=CONST
// RUN: not --crash %t/verify const 2>&1 | FileCheck %s --check-prefix=CONST
// RUN: %t/fast const | FileCheck %s --check-prefix=FAST
// RUN: env WEAVEC_RT_REPORT_FORMAT=json not --crash %t/full heap 2>&1 | FileCheck %s --check-prefix=JSON
#include "Inputs/foreign-lib-contracts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int stack(size_t extra) {
  char buffer[16];
  return lib_fill_past(buffer, sizeof(buffer), extra) + buffer[0];
}

static int heap(size_t extra) {
  char *WEAVEC_COUNTED_BY(24) WEAVEC_OWNED block = malloc(24);
  if (block == NULL)
    return 1;
  int result = lib_fill_past(block, 24, extra) + block[23];
  free(block);
  return result;
}

static int reads(size_t extra) {
  char *WEAVEC_COUNTED_BY(8) WEAVEC_OWNED block = malloc(8);
  if (block == NULL)
    return 1;
  memset(block, 2, 8);
  int result = (int)lib_sum_past(block, 8, extra);
  free(block);
  return result;
}

int main(int argc, char **argv) {
  const char *mode = argc > 1 ? argv[1] : "ok";
  if (strcmp(mode, "const") == 0) {
    printf("%d\n", reads(2));
    return 0;
  }
  if (strcmp(mode, "stack") == 0)
    return stack(3);
  if (strcmp(mode, "heap") == 0)
    return heap(1);
  printf("%d %d %d\n", stack(0), heap(0), reads(0));
  return 0;
}
// OK: 137 145 16
// FAST: 16

// STACK: weavec: foreign-overflow at {{.*}}foreign-overflow.c:35:10: 'lib_fill_past' wrote past the 16 bytes its contract gives argument 1, at 0x{{[0-9a-f]+}}
// STACK-NEXT: {{^    #0 0x[0-9a-f]+ in stack}}
// STACK: weavec: 0x{{[0-9a-f]+}} is 0 bytes after 'buffer' (16 bytes at offset {{[0-9]+}}) in the frame of
// STACK: weavec: the contract is declared at {{.*}}foreign-lib-contracts.h:9:20
// STACK-NEXT: weavec: summary: foreign-overflow at {{.*}}foreign-overflow.c:35:10 in stack (thread T0)

// HEAP: weavec: foreign-overflow at {{.*}}foreign-overflow.c:42:16: 'lib_fill_past' wrote past the 24 bytes its contract gives argument 1, at 0x{{[0-9a-f]+}}
// HEAP: weavec: 0x{{[0-9a-f]+}} is 0 bytes after the 24-byte heap object of type 'char' at 0x{{[0-9a-f]+}}
// HEAP: weavec: the contract is declared at {{.*}}foreign-lib-contracts.h:9:20
// HEAP-NEXT: weavec: summary: foreign-overflow at {{.*}}foreign-overflow.c:42:16 in heap (thread T0)

// JSON: {"weavec":{{[0-9]+}},"kind":"foreign-overflow","proven":false,"site":{"file":"{{.*}}foreign-overflow.c","line":42,"column":16},"what":"'lib_fill_past' wrote past the 24 bytes its contract gives argument 1, at 0x{{[0-9a-f]+}}"
// JSON-SAME: "contract":{"file":"{{.*}}foreign-lib-contracts.h","line":9,"column":20}

// CONST: weavec: foreign-overflow at {{.*}}foreign-overflow.c:52:21: 'lib_sum_past' wrote past the 8 bytes its contract gives argument 1, at 0x{{[0-9a-f]+}}
// CONST: weavec: 0x{{[0-9a-f]+}} is 0 bytes after the 8-byte heap object of type 'char' at 0x{{[0-9a-f]+}}
// CONST: weavec: the contract is declared at {{.*}}foreign-lib-contracts.h:16:23
