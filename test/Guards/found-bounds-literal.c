// RFC 0056 amendment 50: a pointer one past a string literal is in no other
// one, so that the bound found for it is the literal's.
//
// RUN: %weavec_cc -O0 %s -o %t && %t | FileCheck %s --check-prefix=GOOD
// RUN: %weavec_cc -O2 %s -o %t && %t | FileCheck %s --check-prefix=GOOD
// RUN: not --crash %t before 2>&1 | FileCheck %s --check-prefix=BEFORE
// RUN: not --crash %t past 2>&1 | FileCheck %s --check-prefix=PAST
#include <stdio.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct reader {
  const char *WEAVEC_BORROWED p;
};
static const char *const texts[] = {"[abc", "a{5,2}", "xyz", ""};

// GOOD: 13 0
// The character after the last is read, and given back.
__attribute__((noinline)) static int length(struct reader *r) {
  int n = 0;
  while (*r->p++ != '\0')
    n++;
  r->p--;
  return n + *r->p;
}
// BEFORE: weavec: bounds-conversion
// PAST: weavec: pointer-out-of-bounds
__attribute__((noinline)) static int step(struct reader *r, int by) {
  r->p += by;
  return *r->p;
}

int main(int argc, char **argv) {
  int n = 0;
  int ends = 0;
  for (int i = 0; i < 4; i++) {
    struct reader r = {texts[i]};
    n += length(&r);
    ends += *r.p;
  }
  printf("%d %d\n", n, ends);
  if (argc > 1) {
    struct reader r = {texts[2]};
    if (argv[1][0] == 'b')
      return step(&r, -1);
    return step(&r, 4);
  }
  return 0;
}
