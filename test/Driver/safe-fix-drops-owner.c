// RFC 0061 amendment 68: the last call that is given the address of an owner,
// which nothing releases afterwards, releases it: its parameter says so, in the
// header and where the other file defines it.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/main.c
// RUN: cp %S/Inputs/engine.h %S/Inputs/engine.c %t
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix engine.c main.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/engine.h
// RUN: %weavec_cc -O2 -fweavec-safe %t/engine.c %t/main.c -o %t/run && %t/run
// FIX: 0 after
// CHECK: void engine_stop(struct engine *WEAVEC_OWNED *WEAVEC_DROPS e);
#include "engine.h"
int main(void) {
  struct engine *e = engine_new();
  if (e == 0)
    return 1;
  engine_stop(&e);
  return 0;
}
