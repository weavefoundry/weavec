// RFC 0041 amendment 35: what a build system compiles to ask what the compiler
// can do is not held to the rules, and prints no summary: './configure
// CFLAGS=-fweavec-safe' finds what it finds without.
// RUN: rm -rf %t && mkdir -p %t/CMakeFiles/CMakeScratch/TryCompile-a %t/meson-private/tmp1
// RUN: cp %s %t/conftest.c && cp %s %t/program.c
// RUN: cp %s %t/CMakeFiles/CMakeScratch/TryCompile-a/src.c && cp %s %t/meson-private/tmp1/testfile.c
// RUN: cd %t && %weavec_cc -fweavec-safe -fweavec-summary conftest.c -o conftest 2>&1 | count 0
// RUN: cd %t && ./conftest
// RUN: %weavec_cc -fweavec-safe -fweavec-summary -c %t/CMakeFiles/CMakeScratch/TryCompile-a/src.c -o %t/a.o 2>&1 | count 0
// RUN: %weavec_cc -fweavec-safe -fweavec-summary -c %t/meson-private/tmp1/testfile.c -o %t/b.o 2>&1 | count 0
// RUN: cd %t && not %weavec_cc -fweavec-safe -c program.c 2>&1 | FileCheck %s
// RUN: cd %t && not %weavec_cc -fweavec-safe conftest.c program.c -o two 2>&1 | FileCheck %s
// CHECK: [weavec-safe:owner-leak]
#include <stdio.h>
int main(void) {
  FILE *f = fopen("conftest.out", "w");
  return ferror(f) || fclose(f) != 0;
}
