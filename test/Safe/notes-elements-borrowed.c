// RFC 0072 §4: the note of an array whose pointers are borrowed is the
// declaration to write, once, with what else has to be said.
// RUN: rm -rf %t && split-file %s %t
// RUN: not %weavec_cc -fweavec-safe -fsyntax-only %t/lib.c 2>&1 | FileCheck %s

// CHECK: error: 'text' is borrowed for this call and cannot be stored
// CHECK-NEXT: *word = text;
// CHECK: note: fix (certain): declare it 'const char *WEAVEC_BORROWED *word', and at {{.*}}lib.c:{{[0-9:]+}}; and 'text' WEAVEC_KEPT_BY(word){{$}}
// CHECK: error: 'text' is borrowed for this call and 'skip' may keep it
// CHECK: note: fix (certain): declare it 'const char *WEAVEC_BORROWED *at', and at {{.*}}lib.c:{{[0-9:]+}}{{$}}

//--- lib.h
#include <weavec.h>
void next(const char *WEAVEC_NULL_TERMINATED text, const char **word);
int skip(const char **at);
int skipped(const char *WEAVEC_NULL_TERMINATED text);
//--- lib.c
#include "lib.h"
void next(const char *WEAVEC_NULL_TERMINATED text, const char **word) {
  *word = text;
}
int skip(const char **at) { return *at != 0; }
int skipped(const char *WEAVEC_NULL_TERMINATED text) {
  const char *at = text;
  return skip(&at);
}
