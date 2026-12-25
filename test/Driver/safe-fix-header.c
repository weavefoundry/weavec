// RFC 0049 §6: a header that is given an annotation includes weavec.h for
// itself, where the one source that the rules read includes it already: another
// one that includes the header may not.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix a.c | FileCheck %s --check-prefix=FIX
// FIX: 1 error before, 0 after
// RUN: FileCheck %t/check.txt --input-file=%t/a.h
// RUN: cd %t && %weavec_cc -fsyntax-only b.c

//--- check.txt
CHECK: #define A_H
CHECK-NEXT: #include <weavec.h>
CHECK: char *WEAVEC_OWNED name_of(int n);

//--- a.h
#ifndef A_H
#define A_H
char *name_of(int n);
#endif

//--- a.c
#include <weavec.h>
#include "a.h"
#include <stdlib.h>
char *name_of(int n) {
  char *name = malloc(8);
  if (!name)
    abort();
  name[0] = (char)('a' + n % 26);
  name[1] = '\0';
  return name;
}

//--- b.c
#include "a.h"
int first(void) { return name_of(1)[0]; }
