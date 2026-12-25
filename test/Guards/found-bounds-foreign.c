// RFC 0056 amendment 41: a string the C library keeps has no record, and
// reaches to its zero byte: measured, indexed, passed to a library function,
// stored as a declared string and cut in place.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.plain
// RUN: %t.fast | FileCheck %s
// RUN: %t.full | FileCheck %s
// RUN: %t.plain | FileCheck %s
// RUN: not --crash %t.fast 200 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: not --crash %t.full 200 2>&1 | FileCheck %s --check-prefix=PAST
#include <errno.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <weavec.h>

__attribute__((noinline)) static int length(const char *text) {
  return (int)strlen(text);
}
__attribute__((noinline)) static int declared(const char *WEAVEC_NULL_TERMINATED text) {
  return (int)strlen(text);
}
// PAST: weavec: pointer-out-of-bounds at {{.*}}found-bounds-foreign.c:[[@LINE+4]]:10: read of 1 bytes at
// PAST: weavec: the pointer has no declared bound and 0x{{[0-9a-f]+}} has no record (memory WeaveC did not allocate or define): one object, or one string; declare the bound of 'text'
__attribute__((noinline)) static char at(const char *text, int i) {
  // (A string of the C library.)
  return text[i];
}

int main(int argc, char **argv) {
  const char *message = strerror(ENOENT);
  if (argc > 1)
    return at(message, atoi(argv[1]));
  // CHECK: 1 1 1
  printf("%d %d %d\n", length(message) > 5, declared(message) > 5,
         at(message, 3) != 0);
  // CHECK: C 1
  const char *locale = setlocale(LC_ALL, "C");
  if (locale != NULL)
    printf("%s %d\n", locale, length(locale));
  // CHECK: . 1
  const char *point = localeconv()->decimal_point;
  printf("%c %d\n", point[0], length(point));
  // CHECK: Thu Jan  1 00:00:00 1970|
  setenv("TZ", "UTC0", 1);
  const time_t epoch = 0;
  char *when = ctime(&epoch);
  if (when != NULL) {
    when[strcspn(when, "\n")] = 0;
    printf("%s|\n", when);
  }
  return 0;
}
