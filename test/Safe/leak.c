// RFC 0043 amendment 71: a block that lives until the program ends.
// RUN: %weavec_cc -DACCEPT -O2 %s -o %t && %t
// RUN: %weavec check --deny-exempt %s -- -DACCEPT
// RUN: not %weavec_cc -fsyntax-only %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:
// Under another compiler it is the pointer.
// RUN: %clang -DACCEPT -Wall -Werror -I %S/../../resources/include -fsyntax-only %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

// One place that holds a literal, or a new string.
static const char *scheme = "file://";
static char *colors[4];

int set_scheme(const char *s) {
  char *copy = strdup(s);
  if (!copy)
    return -1;
  scheme = weavec_leak(copy);
  return 0;
}
int set_color(unsigned i, const char *s) {
  char *copy = strdup(s);
  if (!copy)
    return -1;
  copy[0] = 'c';
  colors[i % 4] = weavec_leak(copy);
  return 0;
}
int main(void) {
  if (scheme[0] != 'f' || set_scheme("http") != 0 || set_color(1, "red") != 0)
    return 1;
  return strcmp(scheme, "http") != 0 || strcmp(colors[1], "ced") != 0;
}

#ifndef ACCEPT
void lost(const char *s) {
  // CHECK: leak.c:[[#@LINE+2]]:12: error: 'strdup' returns an owner and 'scheme' is not one: the block would have no owner [weavec-safe:owner-leak]
  // CHECK: if the block lives until the program ends, store 'weavec_leak()' of it
  scheme = strdup(s);
}
void again(char *WEAVEC_OWNED s) {
  scheme = weavec_leak(s);
  // CHECK: leak.c:[[#@LINE+1]]:8: error: 's' is used after it was moved to 'weavec_leak' [weavec-safe:owner-moved]
  free(s);
}
#endif
