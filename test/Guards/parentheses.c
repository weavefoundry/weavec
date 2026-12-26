// A step of a pointer in parentheses is one step (the libyaml trial): the
// compiler marked it twice, which made code that moved the pointer to twice its
// value, or stopped the compiler.
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t && %t | FileCheck %s
// CHECK: 5 101 l 111
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct view {
  const char *WEAVEC_BORROWED p;
};
static int count(const char *value) {
  struct view s;
  int n = 0;
  const char *end = value + strlen(value);
  s.p = value;
  while (s.p != end) {
    n++;
    (s.p += 1);
  }
  return n;
}
static int next(struct view *v) { return *(v->p++); }
static int next_of(const char **p) { return ((*p)++)[0]; }

int main(void) {
  char *s = strdup("hello");
  if (!s)
    return 1;
  int n = count(s);
  struct view v = {s};
  int skipped = next(&v);
  int e = *(v.p++);
  const char *at = v.p + (skipped == 'h' ? 1 : 0);
  int l = next_of(&at);
  printf("%d %d %c %d\n", n, e, l, *(at++));
  free(s);
  return 0;
}
