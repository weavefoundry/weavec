// RFC 0059 amendment 17: a file that does not compile is left out, and said,
// and the others are fixed.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix . -- -std=gnu11 > out.txt 2> err.txt
// RUN: FileCheck %s --check-prefix=FIX < %t/out.txt
// RUN: FileCheck %s --check-prefix=LEFT < %t/err.txt
// RUN: FileCheck %s --check-prefix=NAMES < %t/names.h
// FIX: weavec: fix: nothing is left in the files that compile, and 3 files do not;
// LEFT: weavec: fix: left out, as it does not compile: {{.*}}broken.c:2:{{[0-9]+}}: error: {{.*}}later
// LEFT-NEXT: weavec: fix: left out, as it does not compile: {{.*}}common.h:1:{{[0-9]+}}: fatal error: {{.*}} (and 1 other file for the same reason)
// LEFT-NOT: left out
// NAMES: char *WEAVEC_OWNED name_copy(
// Nothing else to fix, it is the error that it was.
// RUN: rm -rf %t.one && split-file %s %t.one
// RUN: cd %t.one && not %weavec fix broken.c -- -std=gnu11 2>&1 | FileCheck %s --check-prefix=ONE
// ONE: weavec: fix: a source does not compile: {{.*}}broken.c

//--- names.h
char *name_copy(const char *name);
//--- names.c
#include <string.h>
#include "names.h"
char *name_copy(const char *name) { return strdup(name); }
//--- main.c
#include <stdlib.h>
#include <stdio.h>
#include "names.h"
int main(void) {
  char *mine = name_copy("a");
  if (mine)
    puts(mine);
  free(mine);
  return 0;
}
//--- broken.c
#include "names.h"
int start(void) { return later(; }
//--- common.h
#include "made-by-the-build.h"
//--- one.c
#include "common.h"
//--- two.c
#include "common.h"
