// RFC 0037 §10, amendment 17: a string or formatting call writes no more
// than the array field it names, whatever the struct is: a global (whose
// field's address is a constant that names no field any more), a static
// local, an element of an array, or a pointer moved inside the field. A
// struct's last field, and code that is WEAVEC_UNSAFE, keep their guards or
// have none.
// RUN: %weavec_cc -O0 -Wno-fortify-source %s -o %t.0
// RUN: %t.0 abc | FileCheck %s --check-prefix=FITS
// RUN: not --crash %t.0 abcdefghijk global 2>&1 | FileCheck %s --check-prefix=GLOBAL
// RUN: not --crash %t.0 abcdefghijk first 2>&1 | FileCheck %s --check-prefix=FIRST
// RUN: not --crash %t.0 abcdefghijk nested 2>&1 | FileCheck %s --check-prefix=NESTED
// RUN: not --crash %t.0 abcdefghijk static 2>&1 | FileCheck %s --check-prefix=STATIC
// RUN: not --crash %t.0 abcdefghijk moved 2>&1 | FileCheck %s --check-prefix=MOVED
// RUN: not --crash %t.0 abcdefghijk element 2>&1 | FileCheck %s --check-prefix=ELEMENT
// RUN: not --crash %t.0 abcdefghijk last 2>&1 | FileCheck %s --check-prefix=LAST
// RUN: %t.0 abcdefghijk unsafe | FileCheck %s --check-prefix=UNSAFE
// RUN: %weavec_cc -O2 -Wno-fortify-source %s -o %t.2
// RUN: %t.2 abc | FileCheck %s --check-prefix=FITS
// RUN: not --crash %t.2 abcdefghijk global 2>&1 | FileCheck %s --check-prefix=GLOBAL
// RUN: not --crash %t.2 abcdefghijk first 2>&1 | FileCheck %s --check-prefix=FIRST
// RUN: not --crash %t.2 abcdefghijk nested 2>&1 | FileCheck %s --check-prefix=NESTED
// RUN: not --crash %t.2 abcdefghijk static 2>&1 | FileCheck %s --check-prefix=STATIC
// RUN: not --crash %t.2 abcdefghijk moved 2>&1 | FileCheck %s --check-prefix=MOVED
// RUN: not --crash %t.2 abcdefghijk element 2>&1 | FileCheck %s --check-prefix=ELEMENT
// RUN: not --crash %t.2 abcdefghijk last 2>&1 | FileCheck %s --check-prefix=LAST
// RUN: %t.2 abcdefghijk unsafe | FileCheck %s --check-prefix=UNSAFE
#include <stdio.h>
#include <string.h>
#include <weavec.h>

struct named {
  char name[8];
  char role[8];
  char last[8];
};
struct pair {
  struct named each[2];
  int after;
};
struct named global;
static struct pair pairs;

WEAVEC_UNSAFE static void raw(const char *text) {
  // (Not the macro of Darwin's headers, which checks the field itself.)
  (strcpy)(global.name, text);
}

int main(int argc, char **argv) {
  static struct named local;
  struct named *p = &global;
  const char *text = argv[1];
  const char *mode = argc > 2 ? argv[2] : "";
  if (strcmp(mode, "global") == 0) {
    // GLOBAL: weavec: intra-object-overflow at {{.*}}field-limits.c:[[@LINE+1]]:{{[0-9]+}}: write of 12 bytes
    strcpy(global.role, text);
  } else if (strcmp(mode, "first") == 0) {
    // FIRST: weavec: intra-object-overflow at {{.*}}field-limits.c:[[@LINE+1]]:{{[0-9]+}}: write of 12 bytes
    strcpy(global.name, text);
  } else if (strcmp(mode, "nested") == 0) {
    // NESTED: weavec: intra-object-overflow at {{.*}}field-limits.c:[[@LINE+1]]:{{[0-9]+}}: write of 13 bytes
    sprintf(pairs.each[0].name, "%s!", text);
  } else if (strcmp(mode, "static") == 0) {
    // STATIC: weavec: intra-object-overflow at {{.*}}field-limits.c:[[@LINE+1]]:{{[0-9]+}}: write of 12 bytes
    snprintf(local.name, 16, "%s", text);
  } else if (strcmp(mode, "moved") == 0) {
    // MOVED: weavec: intra-object-overflow at {{.*}}field-limits.c:[[@LINE+1]]:{{[0-9]+}}: write of 12 bytes
    strcpy(p->name + 2, text);
  } else if (strcmp(mode, "element") == 0) {
    // ELEMENT: weavec: intra-object-overflow at {{.*}}field-limits.c:[[@LINE+1]]:{{[0-9]+}}: write of 12 bytes
    strcpy(&p->name[2], text);
  } else if (strcmp(mode, "last") == 0) {
    // LAST: weavec: global-buffer-overflow at {{.*}}field-limits.c:[[@LINE+1]]:{{[0-9]+}}: write of 12 bytes
    strcpy(global.last, text);
  } else if (strcmp(mode, "unsafe") == 0) {
    raw(text);
  } else {
    strcpy(global.name, text);
    strcat(&global.name[1], text);
    sprintf(pairs.each[1].name + 1, "%s", text);
    snprintf(local.name, sizeof local.name, "%s", text);
  }
  // FITS: abcabc||abc|abc
  // UNSAFE: abcdefghijk|ijk
  printf("%s|%s|%s|%s\n", global.name, global.role, &pairs.each[1].name[1],
         local.name);
  return 0;
}
