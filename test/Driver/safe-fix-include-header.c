// RFC 0061 amendment 42: a header that is given an annotation includes
// <weavec.h> itself, unless something that it includes does: another file may
// include it first. And a line of the source that a message quotes, with
// 'error: ' in it, is no error of the compiler.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix a.c b.c 2>&1 | FileCheck %s
// RUN: FileCheck %s --check-prefix=HEADER --input-file=%t/h.h
// RUN: cd %t && %weavec_cc -fweavec-safe a.c b.c -o prog && ./prog
// CHECK-NOT: broke a compile
// CHECK-NOT: does not compile
// CHECK: 0 after
// HEADER: #define H_H
// HEADER: #include <weavec.h>
// HEADER: void name_keep(const char *WEAVEC_BORROWED *slot, const char *WEAVEC_KEPT_BY(slot) name);
//--- base.h
#ifndef BASE_H
#define BASE_H
#include <weavec.h>
struct message {
  const char *WEAVEC_OWNED text;
};
#endif
//--- h.h
#ifndef H_H
#define H_H
void name_keep(const char **slot, const char *name);
#endif
//--- a.c
#include "base.h"
#include "h.h"
void name_keep(const char **slot, const char *name) { *slot = name; }
//--- b.c
#include "h.h"
#include <stdio.h>
void log_message(int level, const char *format, ...);
void log_message(int level, const char *format, ...) {
  if (level > 5)
    puts(format);
}
int main(void) {
  const char *p;
  name_keep(&p, "a");
  log_message(1, "error: %s: error: ", p);
  return p == 0;
}
