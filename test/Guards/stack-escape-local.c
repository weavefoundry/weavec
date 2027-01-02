// RFC 0041 §6, amendment 20: a safe C function whose result points to one
// of its locals, or holds a pointer to one, stops at its return, in the
// fast and the checked build and at every level, before its caller reads
// through it. The rule `escape` rejects the forms it sees
// (test/Safe/escape.c); these go through memory, a call or a branch.
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=full %s -o %t
// RUN: %t | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t 0 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t 1 2>&1 | FileCheck %s --check-prefix=LARGE
// RUN: not --crash %t 2 2>&1 | FileCheck %s --check-prefix=FOUND
// RUN: not --crash %t 3 2>&1 | FileCheck %s --check-prefix=BRANCH
// RUN: not --crash %t 4 2>&1 | FileCheck %s --check-prefix=SCOPE
// RUN: not --crash %t 5 2>&1 | FileCheck %s --check-prefix=GUARDED
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t
// RUN: %t | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t 0 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t 1 2>&1 | FileCheck %s --check-prefix=LARGE
// RUN: not --crash %t 2 2>&1 | FileCheck %s --check-prefix=FOUND
// RUN: not --crash %t 3 2>&1 | FileCheck %s --check-prefix=BRANCH
// RUN: not --crash %t 4 2>&1 | FileCheck %s --check-prefix=SCOPE
// RUN: not --crash %t 5 2>&1 | FileCheck %s --check-prefix=GUARDED
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=bounds %s -o %t
// RUN: %t | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t 0 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t 1 2>&1 | FileCheck %s --check-prefix=LARGE
// RUN: not --crash %t 2 2>&1 | FileCheck %s --check-prefix=FOUND
// RUN: not --crash %t 3 2>&1 | FileCheck %s --check-prefix=BRANCH
// RUN: not --crash %t 4 2>&1 | FileCheck %s --check-prefix=SCOPE
// RUN: not --crash %t 5 2>&1 | FileCheck %s --check-prefix=GUARDED
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=bounds %s -o %t
// RUN: %t | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t 0 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t 1 2>&1 | FileCheck %s --check-prefix=LARGE
// RUN: not --crash %t 2 2>&1 | FileCheck %s --check-prefix=FOUND
// RUN: not --crash %t 3 2>&1 | FileCheck %s --check-prefix=BRANCH
// RUN: not --crash %t 4 2>&1 | FileCheck %s --check-prefix=SCOPE
// RUN: not --crash %t 5 2>&1 | FileCheck %s --check-prefix=GUARDED
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

#define NOINLINE __attribute__((noinline)) static

struct small { int *p; };
NOINLINE struct small member(int x) {
  int v = x;
  struct small s;
  s.p = &v;
  // MEMBER: weavec: stack-escape at {{.*}}stack-escape-local.c:{{[0-9]+}}:{{[0-9]+}}: result of 'member' points to its local 'v'
  return s;
}

struct large { long pad[8]; struct small s; };
NOINLINE struct large nested(int x) {
  int v = x;
  struct large l = {0};
  l.s.p = &v;
  // LARGE: weavec: stack-escape at {{.*}}stack-escape-local.c:{{[0-9]+}}:{{[0-9]+}}: result of 'nested' points to its local 'v'
  return l;
}

static char none[4];
WEAVEC_GUARDED NOINLINE void *hidden(void *p) {
  static void *volatile given;
  given = p;
  return given;
}
NOINLINE char *found(int x) {
  char text[8] = "abc";
  text[x % 3] = 'z';
  // FOUND: weavec: stack-escape at {{.*}}stack-escape-local.c:{{[0-9]+}}:{{[0-9]+}}: result of 'found' points to its local 'text'
  // (`escape` says so of a variable when it compiles, and not of a member.)
  struct { char *at; } s = {strchr(text, 'z')};
  if (x < 0)
    s.at = none;
  return s.at;
}

static int kept;
NOINLINE int *branch(int x) {
  int v = x;
  int *p = &kept;
  if (x > 1)
    p = hidden(&v);
  // BRANCH: weavec: stack-escape at {{.*}}stack-escape-local.c:{{[0-9]+}}:{{[0-9]+}}: result of 'branch' points into its own frame at 0x{{[0-9a-f]+}}
  return p;
}

NOINLINE int *scope(int x) {
  int *p = &kept;
  for (int i = 0; i < x; ++i) {
    int v = i;
    p = hidden(&v);
    *p += 1;
  }
  // SCOPE: weavec: stack-escape at {{.*}}stack-escape-local.c:{{[0-9]+}}:{{[0-9]+}}: result of 'scope' points into its own frame at 0x{{[0-9a-f]+}}
  return p;
}

NOINLINE int *guarded(int x) {
  int v = x;
  // GUARDED: weavec: stack-escape at {{.*}}stack-escape-local.c:{{[0-9]+}}:{{[0-9]+}}: result of 'guarded' points into its own frame at 0x{{[0-9a-f]+}}
  return hidden(&v);
}

// What is not the local's leaves: a value read through its address, another
// object the same pointer holds later, a copy.
NOINLINE struct small other(int *WEAVEC_ESCAPES q, int x) {
  int v = x;
  struct small s = {&v};
  *q = *s.p;
  s.p = q;
  return s;
}
NOINLINE int value(int x) {
  for (int i = 0;; ++i) {
    int v = i * x;
    int *p = &v;
    int **pp = &p;
    if (**pp > 10)
      return **pp;
  }
}
NOINLINE char *copy(char *WEAVEC_ESCAPES to, const char *from) {
  char text[16];
  return strcpy(to, strcpy(text, from));
}

int main(int argc, char **argv) {
  switch (argc > 1 ? atoi(argv[1]) : -1) {
  case 0: (void)member(1); break;
  case 1: (void)nested(1); break;
  case 2: (void)found(1); break;
  case 3: (void)branch(2); break;
  case 4: (void)scope(1); break;
  case 5: printf("%d\n", *guarded(1)); break;
  default: {
    int q = 0;
    char to[16];
    // FINE: 4 12 0 0 copied
    printf("%d %d", *other(&q, 4).p, value(3));
    printf(" %d %d %s\n", *branch(1), *scope(0), copy(to, "copied"));
  }
  }
  return 0;
}
