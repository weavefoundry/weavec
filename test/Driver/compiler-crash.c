// A compile that a signal ends is an error that says so, in 'weavec check' and
// in 'weavec fix', which fixes the other files.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && not %weavec check . 2>&1 | FileCheck %s --check-prefix=CHECK
// RUN: cd %t && %weavec fix . 2>&1 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=NAMES < %t/names.c
// CHECK: crashes.c{{.*}}: error: the compiler crashed on this file, which is a bug in WeaveC: please report it
// FIX: weavec: fix: left out, as it does not compile: {{.*}}crashes.c: error: the compiler crashed on this file
// FIX: nothing is left in the files that compile, and 1 file does not;
// NAMES: char *WEAVEC_OWNED name_copy(

//--- names.c
#include <string.h>
char *name_copy(const char *name) { return strdup(name); }
//--- crashes.c
int one(void) { return 1; }
#pragma clang __debug crash
