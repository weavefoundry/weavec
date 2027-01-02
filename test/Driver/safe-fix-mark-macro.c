// RFC 0061 amendment 76: the mark goes after the includes, not into a
// conditional that the file begins with and that guards only a macro.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix . -- -std=gnu11 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s < %t/version.c
// RUN: FileCheck %s --check-prefix=HEADER < %t/version.h
// RUN: %weavec_cc -std=gnu11 -D_GNU_SOURCE -fsyntax-only %t/version.c
// RUN: %weavec_cc -std=gnu11 -fsyntax-only %t/version.c
// FIX: weavec: fix: nothing is left
// CHECK: #endif
// CHECK-NOT: WEAVEC_SAFE_FILE
// CHECK: #include <stdlib.h>
// CHECK-NEXT: #include <string.h>
// CHECK-NEXT: WEAVEC_SAFE_FILE
// HEADER: #define VERSION_H
// HEADER-NEXT: #include <weavec.h>
// HEADER-NEXT: struct version
//--- version.h
/* A header. */
#ifndef VERSION_H
#define VERSION_H
struct version { char *text; };
int version_set(struct version *v, const char *text);
void version_end(struct version *v);
#endif /* VERSION_H */

/* vim: set ts=4: */
//--- version.c
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "version.h"

#include <stdlib.h>
#include <string.h>

int version_set(struct version *v, const char *text) {
  v->text = strdup(text);
  return v->text == NULL;
}
void version_end(struct version *v) { free(v->text); }
