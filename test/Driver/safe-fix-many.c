// `weavec fix` reads every error of a file whose flags have -fweavec-safe,
// however many there are: Clang's limit of 20 is not a compile that fails.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/many.c && cd %t
// RUN: %weavec fix many.c -- -std=c17 -fweavec-safe | FileCheck %s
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
#define LEAKS(NAME) LEAK(NAME##0) LEAK(NAME##1) LEAK(NAME##2) LEAK(NAME##3)
LEAKS(a)
LEAKS(b)
LEAKS(c)
LEAKS(d)
LEAKS(e)
LEAKS(f)

// CHECK: weavec: fix: round 1: 1 edit in 1 file (1 certain, 0 likely); 24 errors after
// CHECK: weavec: fix: 1 edit in 1 file; 25 errors before, 24 after: 0 with a choice or a withdrawn fix, 24 with no fix
