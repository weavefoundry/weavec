// RFC 0043 amendment 181: a pointer whose block is gone, given to a call that
// may set it, is null before the call: one that the call does not set is not
// what it was.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe %s -o %t.O0
// RUN: %t.O0 | FileCheck %s
// CHECK: hello
// CHECK-NEXT: none
// CHECK-NEXT: next
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct map {
  char *WEAVEC_OWNED first;
  char *WEAVEC_OWNED second;
};

static int next(const struct map *m, int it, const char **v) {
  if (it == 1)
    *v = m->second;
  return it < 2 ? it + 1 : 0;
}

int main(void) {
  struct map m = {strdup("hello"), strdup("next")};
  int it = 0;
  const char *v = m.first;
  if (v)
    puts(v);
  free(m.first);
  m.first = NULL;
  while ((it = next(&m, it, &v)))
    puts(v ? v : "none");
  free(m.second);
  return 0;
}
