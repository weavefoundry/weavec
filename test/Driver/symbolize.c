// RFC 0040 §4.2, §4.4: weavec-cc --weavec-symbolize answers llvm-symbolizer's
// protocol from a module's line tables, and rewrites a saved report's
// frames that name only a module and an offset.
// REQUIRES: host-linux
// RUN: %weavec_cc -O0 -gline-tables-only %s -o %t
// RUN: sh -c 'echo "CODE \"$0\" 0x$(llvm-nm "$0" | grep " T target$" | cut -d" " -f1)"' %t \
// RUN:   | %weavec_cc --weavec-symbolize | FileCheck %s
// RUN: sh -c 'echo "    #0 0x1 in ? ($0+0x$(llvm-nm "$0" | grep " T target$" | cut -d" " -f1))"' %t > %t.log
// RUN: %weavec_cc --weavec-symbolize %t.log | FileCheck %s --check-prefix=LOG
int target(int x) { return x * 3; }
int main(int argc, char **argv) { (void)argv; return target(argc); }
// CHECK: target
// CHECK-NEXT: {{.*}}symbolize.c:10:
// CHECK-EMPTY:
// LOG: #0 0x1 in target {{.*}}symbolize.c:10:
// A JSON report's frames are named the same way (issue 109): the function,
// the file and its line, and every frame that was inlined there; the rest of
// the line stays as it is. A module that is not there is said once.
// RUN: %weavec_cc -O2 -DREPORT %s -o %t.report
// RUN: env WEAVEC_RT_REPORT_FORMAT=json WEAVEC_RT_SYMBOLIZE=0 WEAVEC_RT_HEAP_STACKS=8 not --crash %t.report 2> %t.json
// RUN: FileCheck %s --check-prefix=UNNAMED < %t.json
// RUN: %weavec_cc --weavec-symbolize %t.json | FileCheck %s --check-prefix=JSON
// RUN: sed 's,"module":"[^"]*symbolize,"module":"/nowhere/symbolize,g' %t.json > %t.moved
// RUN: %weavec_cc --weavec-symbolize %t.moved 2>&1 | FileCheck %s --check-prefix=MOVED
// UNNAMED: "function":null,"file":null
// JSON: {"weavec":[[#]],"kind":"heap-buffer-overflow","proven":false,"site":
// JSON-SAME: "stack":[{"pc":"[[PC:0x[0-9a-f]+]]","module":"{{[^"]*}}symbolize.c.tmp.report","offset":"[[AT:0x[0-9a-f]+]]","function":"get","file":"{{[^"]*}}symbolize.c","line":[[#@LINE+8]],"column":{{[1-9][0-9]*}},"inlined":true},{"pc":"[[PC]]","module":"{{[^"]*}}","offset":"[[AT]]","function":"report","file":"{{[^"]*}}symbolize.c","line":[[#@LINE+16]],"column":{{[1-9][0-9]*}},"inlined":false}
// JSON-SAME: "object":{"memory":"heap",
// JSON-SAME: "allocated":[{{.*}}"function":"make","file":"{{[^"]*}}symbolize.c","line":[[#@LINE+8]],
// JSON-SAME: ]}}{{$}}
// MOVED-COUNT-1: warning: no '/nowhere/symbolize.c.tmp.report' here to name its frames from
// MOVED: "function":null,"file":null
#ifdef REPORT
#include <stdlib.h>
static int get(int *p, int i) { return p[i]; }
__attribute__((noinline)) static int *make(void) {
  int *p = malloc(16);
  *(volatile int *)p = 0;
  return p;
}
__attribute__((constructor, noinline)) static void report(void) {
  int *p = make();
  *(volatile int *)p = get(p, 4);
}
#endif
