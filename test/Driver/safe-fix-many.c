// `weavec fix` reads every error of a file whose flags have -fweavec-safe,
// however many there are: Clang's limit of 20 is not a compile that fails.
// Nor is one the file's flags set, or -Wfatal-errors, for `weavec check` too.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/many.c && cd %t
// RUN: not %weavec check many.c -- -std=c17 -ferror-limit=3 -Wfatal-errors | FileCheck %s --check-prefix=ALL
// RUN: %weavec fix many.c -- -std=c17 -fweavec-safe | FileCheck %s
// RUN: cp %s many.c
// RUN: %weavec fix many.c -- -std=c17 -fweavec-safe -ferror-limit=3 -Wfatal-errors | FileCheck %s
// RUN: cp %s many.c
// RUN: %weavec fix many.c -- -std=c17 -fweavec-safe -Xclang -ferror-limit -Xclang 3 | FileCheck %s
// ALL: weavec: 25 errors from
#include <stdlib.h>
#include <weavec.h>

struct holder {
  int *kept;
};
void keep(struct holder *h, int *p) { h->kept = p; }

#define LEAK(NAME)                                                             \
  void NAME(void) {                                                            \
    int *p = malloc(sizeof *p);                                                \
    if (p)                                                                     \
      *p = 1;                                                                  \
  }
LEAK(leak0)
LEAK(leak1)
LEAK(leak2)
LEAK(leak3)
LEAK(leak4)
LEAK(leak5)
LEAK(leak6)
LEAK(leak7)
LEAK(leak8)
LEAK(leak9)
LEAK(leak10)
LEAK(leak11)
LEAK(leak12)
LEAK(leak13)
LEAK(leak14)
LEAK(leak15)
LEAK(leak16)
LEAK(leak17)
LEAK(leak18)
LEAK(leak19)
LEAK(leak20)
LEAK(leak21)
LEAK(leak22)
LEAK(leak23)

// CHECK: weavec: fix: round 1: 1 edit in 1 file (1 certain, 0 likely); 24 errors after
// CHECK: weavec: fix: 1 edit in 1 file; 25 errors before, 24 after: 0 with a choice or a withdrawn fix, 24 with no fix
