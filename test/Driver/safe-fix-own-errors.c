// RFC 0049 amendment 29: an error with a name of Clang's that WeaveC makes of
// one of its warnings stops no fix: it was there before.
// RUN: rm -rf %t && mkdir -p %t && grep -v RUN %s > %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c -- -fweavec-safe | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c --check-prefix=WRITTEN
// FIX: 1 error before, 0 after
// FIX: 1 error with a name of Clang's, such as '-Wformat-nonliteral', is left too
// WRITTEN: int *WEAVEC_ESCAPES p) { h->kept = p; }
#include <stdio.h>
#include <weavec.h>
struct holder { int *kept; };
void keep(struct holder *h, int *p) { h->kept = p; }
void show(char conversion, int n) {
  char form[8], text[40];
  snprintf(form, sizeof form, "%%%c", conversion);
  snprintf(text, sizeof text, form, n);
  puts(text);
}
