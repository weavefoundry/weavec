// RFC 0059 amendment 14: when an error is about owners, `weavec check` names
// the functions that end the program and do not say so: the rules go on to
// the code after a call of one.
// RUN: rm -rf %t && split-file %s %t && cd %t
// RUN: env WEAVEC_CACHE_DIR=%t/cache not %weavec check . -- -std=c17 | FileCheck %s
// RUN: env WEAVEC_CACHE_DIR=%t/cache not %weavec check . --format=json -- -std=c17 | FileCheck %s --check-prefix=JSON
// RUN: sed -i.bak 's/^void die/_Noreturn void die/' die.h
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec check . -- -std=c17 | FileCheck %s --check-prefix=FIXED --implicit-check-not=_Noreturn

// CHECK: use.c:8:5: error: returning while 'block' may still own its block [weavec-safe:owner-leak]
// CHECK: weavec: 'die' (die.c:4) ends the program and is not declared '_Noreturn', so the rules go on to the code after a call in another file ('weavec fix' declares it)
// JSON: "neverReturn":["die"]
// FIXED: weavec: no errors

//--- die.h
void die(void);
//--- die.c
#include "die.h"
#include <stdio.h>
#include <stdlib.h>
void die(void) {
  fputs("stopped\n", stderr);
  exit(1);
}
//--- use.c
#include "die.h"
#include <stdlib.h>
int use(int n) {
  int *block = malloc(sizeof *block);
  if (n < 0) {
    die();
    // Not reached, which only die.c says.
    return 0;
  }
  free(block);
  return n;
}
