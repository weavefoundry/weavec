// RFC 0056 amendment 49: a position that a safe function stores, passes or
// returns stayed with its object: `r->cur += n` past the end, into the block
// after it, stops where it is stored, and not where another function finds
// the other block's bound. So does a step of a local whose address the
// function gives away. A pointer may go to the end and back.
// RUN: %weavec_cc -O2 %s -o %t.fast
// RUN: %weavec_cc -O2 -fweavec-safe-checks=full %s -o %t.full
// RUN: %weavec_cc -O0 %s -o %t.plain
// RUN: %t.fast | FileCheck %s
// RUN: %t.full | FileCheck %s
// RUN: %t.plain | FileCheck %s
// RUN: not --crash %t.fast member 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t.full member 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t.plain member 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t.fast below 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t.fast result 2>&1 | FileCheck %s --check-prefix=RESULT
// RUN: not --crash %t.fast passed 2>&1 | FileCheck %s --check-prefix=PASSED
// RUN: not --crash %t.fast assigned 2>&1 | FileCheck %s --check-prefix=ASSIGNED
// RUN: not --crash %t.fast local 2>&1 | FileCheck %s --check-prefix=LOCAL
// RUN: not --crash %t.full local 2>&1 | FileCheck %s --check-prefix=LOCAL
// RUN: not --crash %t.plain local 2>&1 | FileCheck %s --check-prefix=LOCAL
// RUN: not --crash %t.fast steps 2>&1 | FileCheck %s --check-prefix=STEPS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
WEAVEC_SAFE_FILE

#define NOINLINE __attribute__((noinline))

struct reader {
  const int *WEAVEC_BORROWED cur;
  const int *WEAVEC_BORROWED end;
};

NOINLINE static void skip(struct reader *r, int n) {
  // MEMBER: bounds-conversion at {{.*}}positions-inside.c:[[@LINE+1]]:{{[0-9]+}}: {{0x[0-9a-f]+}} is outside the object it was made from
  r->cur += n;
}
NOINLINE static int peek(const struct reader *r) { return *r->cur; }
NOINLINE static const int *at(const int *p, int n) {
  // RESULT: bounds-conversion at {{.*}}positions-inside.c:[[@LINE+1]]:{{[0-9]+}}: {{0x[0-9a-f]+}} is outside the object
  return p + n;
}
NOINLINE static int first(const int *p) { return *p; }
NOINLINE static int behind(const int **p) { return **p; }
NOINLINE static int next(const int **p, const int *end) {
  return *p < end ? *(*p)++ : -1;
}

int main(int argc, char **argv) {
  const char *which = argc > 1 ? argv[1] : "";
  int *a = calloc(4, sizeof *a);
  int *b = calloc(4, sizeof *b);
  if (a == NULL || b == NULL)
    abort();
  for (int i = 0; i < 4; ++i)
    a[i] = i + 1;
  struct reader r = {a, a + 4};
  int far = (int)(b - a);
  if (strcmp(which, "member") == 0) {
    skip(&r, far);
    printf("%d\n", peek(&r));
  } else if (strcmp(which, "below") == 0) {
    skip(&r, -1);
  } else if (strcmp(which, "result") == 0) {
    printf("%d\n", *at(a, far));
  } else if (strcmp(which, "passed") == 0) {
    // PASSED: bounds-conversion at {{.*}}positions-inside.c:[[@LINE+1]]:{{[0-9]+}}: {{0x[0-9a-f]+}} is outside the object
    printf("%d\n", first(a + far));
  } else if (strcmp(which, "assigned") == 0) {
    // ASSIGNED: bounds-conversion at {{.*}}positions-inside.c:[[@LINE+1]]:{{[0-9]+}}: {{0x[0-9a-f]+}} is outside the object
    r.cur = a + far;
    printf("%d\n", peek(&r));
  } else if (strcmp(which, "local") == 0) {
    const int *p = a;
    // LOCAL: bounds-conversion at {{.*}}positions-inside.c:[[@LINE+1]]:{{[0-9]+}}: {{0x[0-9a-f]+}} is outside the object
    p += far;
    printf("%d\n", behind(&p));
  } else if (strcmp(which, "steps") == 0) {
    const int *p = a;
    while (far-- > 0)
      // STEPS: bounds-conversion at {{.*}}positions-inside.c:[[@LINE+1]]:{{[0-9]+}}: {{0x[0-9a-f]+}} is outside the object
      p++;
    printf("%d\n", behind(&p));
  } else {
    // CHECK: 1 10
    skip(&r, 4);
    skip(&r, -4);
    const int *p = a;
    int sum = 0;
    for (int x; (x = next(&p, a + 4)) != -1;)
      sum += x;
    printf("%d %d\n", peek(&r), sum);
  }
  free(a);
  free(b);
  return 0;
}
