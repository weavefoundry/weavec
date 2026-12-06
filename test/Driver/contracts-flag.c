// RFC 0057 §3.1: -fweavec-contracts=<header> includes a header of
// contracts in every C and C++ unit, after the command line's own -include
// files, so a build system gives a program its contracts in one flag: the
// call below has none without it and its contract with it, which is
// compared at run time. The flag may be repeated, reaches each unit of a
// compile of several, leaves an assembly input alone, and a header that is
// not there is Clang's error.
// RUN: rm -rf %t && mkdir -p %t && cp %S/Inputs/foreign/* %t/
// RUN: cd %t && %weavec_cc -O1 -fno-weavec -c lib.c -o lib.o
// RUN: cd %t && %weavec_cc -O1 -fweavec-safe -c %s -o plain.o
// RUN: cd %t && not %weavec_cc plain.o lib.o -o prog 2>&1 | FileCheck %s --check-prefix=OPEN
// OPEN: error: 'lib_fill' is called by safe code and no code WeaveC compiled defines it [weavec-safe:foreign-call]
//
// RUN: cd %t && %weavec_cc -O1 -fweavec-safe -fweavec-contracts=contracts.h %s lib.o -o prog
// RUN: %t/prog 8 | FileCheck %s --check-prefix=OK
// RUN: not --crash %t/prog 9 2>&1 | FileCheck %s --check-prefix=PAST
// OK: 8
// PAST: weavec: pointer-out-of-bounds at {{.*}}contracts-flag.c:40:18: write of 9 bytes
// PAST: weavec: the contract is declared at {{.*}}contracts.h:2:20
//
// Twice, with -include, and for two units at once.
// RUN: cd %t && echo '#define FROM_SECOND 1' > second.h
// RUN: cd %t && %weavec_cc -O1 -fweavec-safe -include %S/Inputs/foreign/lib.h -fweavec-contracts=contracts.h -fweavec-contracts=second.h -DNEEDS_SECOND -c %s helper.c
// RUN: cd %t && %weavec_cc -E -fweavec-contracts=contracts.h %s | FileCheck %s --check-prefix=TEXT
// TEXT: __attribute__((annotate("weavec.foreign"))) int lib_fill(char *{{.*}}"weavec.counted_by", "n"{{.*}} out, int n);
//
// RUN: cd %t && %weavec_cc -fweavec-contracts=contracts.h -c %S/Inputs/empty.S -o empty.o
// RUN: cd %t && not %weavec_cc -fweavec-contracts=missing.h -c %s -o none.o 2>&1 | FileCheck %s --check-prefix=MISSING
// MISSING: fatal error: 'missing.h' file not found
#include <stdio.h>
#include <stdlib.h>
#include "Inputs/foreign/lib.h"
#if defined(NEEDS_SECOND) && !defined(FROM_SECOND)
#error "the second contracts header was not included"
#endif

int main(int argc, char **argv) {
  char text[8];
  int n = argc > 1 ? atoi(argv[1]) : 0;
  printf("%d\n", lib_fill(text, n));
  return 0;
}
