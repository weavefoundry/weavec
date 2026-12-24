// A report names a file so that it can be opened from where the program was
// compiled: by the path the command gave, or, where Clang's debug information
// splits an absolute path at the directory it shares with the compile's, by
// the whole path.
// RUN: rm -rf %t.dir && mkdir -p %t.dir/src/deep %t.dir/build
// RUN: cp %s %t.dir/src/deep/a.c
// RUN: cd %t.dir/build && %weavec_cc -O2 %t.dir/src/deep/a.c -o absolute
// RUN: not --crash %t.dir/build/absolute 2>&1 | FileCheck %s --check-prefix=ABSOLUTE -DDIR=%t.dir
// RUN: not --crash %t.dir/build/absolute global 2>&1 | FileCheck %s --check-prefix=GLOBAL -DDIR=%t.dir
// RUN: env WEAVEC_RT_REPORT_FORMAT=json not --crash %t.dir/build/absolute 2>&1 | FileCheck %s --check-prefix=JSON -DDIR=%t.dir
// RUN: cd %t.dir/build && %weavec_cc -O2 ../src/deep/a.c -o relative
// RUN: not --crash %t.dir/build/relative 2>&1 | FileCheck %s --check-prefix=RELATIVE
// ABSOLUTE: weavec: heap-buffer-overflow at [[DIR]]/src/deep/a.c:[[#LINE:]]:
// ABSOLUTE: weavec: summary: heap-buffer-overflow at [[DIR]]/src/deep/a.c:[[#LINE]]:
// GLOBAL: weavec: global-buffer-overflow at [[DIR]]/src/deep/a.c:
// GLOBAL: 'table' defined at [[DIR]]/src/deep/a.c
// JSON: "file":"[[DIR]]/src/deep/a.c"
// RELATIVE: weavec: heap-buffer-overflow at ../src/deep/a.c:
#include <stdlib.h>

int table[4];

int main(int argc, char **argv) {
  (void)argv;
  if (argc > 1)
    return *(volatile int *)((char *)table + 14 + argc);
  char *p = malloc(8);
  p[argc + 7] = 1;
  free(p);
  return 0;
}
