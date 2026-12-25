// RFC 0042 §4, amendment 24: an array inside a struct that is itself a
// member stays in its array: `o->in.name[i]` does not reach the member after
// `in`, though `name` is the last member of its own struct. Clang's default
// takes every last array as one that may run on (`-fstrict-flex-arrays=0`),
// which no safe function does; an array of one element, of none or of no
// size runs on only where nothing follows its struct. A pointer made from an
// element, a constant distance past the array and a library's write are held
// to the array too (RFC 0056 amendment 39); all of a two-dimensional array is
// reached from its first element, as C code does.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.0
// RUN: %t.0 | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t.0 0 2>&1 | FileCheck %s --check-prefix=NESTED
// RUN: not --crash %t.0 1 2>&1 | FileCheck %s --check-prefix=ONE
// RUN: not --crash %t.0 2 2>&1 | FileCheck %s --check-prefix=NONE
// RUN: not --crash %t.0 3 2>&1 | FileCheck %s --check-prefix=UNION
// RUN: not --crash %t.0 4 2>&1 | FileCheck %s --check-prefix=ELEMENT
// RUN: not --crash %t.0 5 2>&1 | FileCheck %s --check-prefix=PASSED
// RUN: not --crash %t.0 6 2>&1 | FileCheck %s --check-prefix=INNER
// RUN: not --crash %t.0 7 2>&1 | FileCheck %s --check-prefix=WALK
// RUN: not --crash %t.0 8 2>&1 | FileCheck %s --check-prefix=FIXED
// RUN: not --crash %t.0 9 2>&1 | FileCheck %s --check-prefix=COPY
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.2
// RUN: %t.2 | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t.2 0 2>&1 | FileCheck %s --check-prefix=NESTED
// RUN: not --crash %t.2 1 2>&1 | FileCheck %s --check-prefix=ONE
// RUN: not --crash %t.2 2 2>&1 | FileCheck %s --check-prefix=NONE
// RUN: not --crash %t.2 3 2>&1 | FileCheck %s --check-prefix=UNION
// RUN: not --crash %t.2 4 2>&1 | FileCheck %s --check-prefix=ELEMENT
// RUN: not --crash %t.2 5 2>&1 | FileCheck %s --check-prefix=PASSED
// RUN: not --crash %t.2 6 2>&1 | FileCheck %s --check-prefix=INNER
// RUN: not --crash %t.2 7 2>&1 | FileCheck %s --check-prefix=WALK
// RUN: not --crash %t.2 8 2>&1 | FileCheck %s --check-prefix=FIXED
// RUN: not --crash %t.2 9 2>&1 | FileCheck %s --check-prefix=COPY
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t.full 0 2>&1 | FileCheck %s --check-prefix=NESTED
// RUN: not --crash %t.full 1 2>&1 | FileCheck %s --check-prefix=ONE
// RUN: not --crash %t.full 2 2>&1 | FileCheck %s --check-prefix=NONE
// RUN: not --crash %t.full 3 2>&1 | FileCheck %s --check-prefix=UNION
// RUN: not --crash %t.full 4 2>&1 | FileCheck %s --check-prefix=ELEMENT
// RUN: not --crash %t.full 5 2>&1 | FileCheck %s --check-prefix=PASSED
// RUN: not --crash %t.full 6 2>&1 | FileCheck %s --check-prefix=INNER
// RUN: not --crash %t.full 7 2>&1 | FileCheck %s --check-prefix=WALK
// RUN: not --crash %t.full 8 2>&1 | FileCheck %s --check-prefix=FIXED
// RUN: not --crash %t.full 9 2>&1 | FileCheck %s --check-prefix=COPY
// RUN: %weavec_cc -O2 %s -o %t.plain
// RUN: %t.plain | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t.plain 0 2>&1 | FileCheck %s --check-prefix=NESTED
// RUN: not --crash %t.plain 1 2>&1 | FileCheck %s --check-prefix=ONE
// RUN: not --crash %t.plain 2 2>&1 | FileCheck %s --check-prefix=NONE
// RUN: not --crash %t.plain 3 2>&1 | FileCheck %s --check-prefix=UNION
// RUN: not --crash %t.plain 4 2>&1 | FileCheck %s --check-prefix=ELEMENT
// RUN: not --crash %t.plain 5 2>&1 | FileCheck %s --check-prefix=PASSED
// RUN: not --crash %t.plain 6 2>&1 | FileCheck %s --check-prefix=INNER
// RUN: not --crash %t.plain 7 2>&1 | FileCheck %s --check-prefix=WALK
// RUN: not --crash %t.plain 8 2>&1 | FileCheck %s --check-prefix=FIXED
// RUN: not --crash %t.plain 9 2>&1 | FileCheck %s --check-prefix=COPY
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct inner { int n; char name[8]; };
struct outer { struct inner in; int *p; };
WEAVEC_SAFE static void nested(struct outer *o, int i) {
  // NESTED: weavec: {{index|pointer}}-out-of-bounds at {{.*}}nested-arrays.c:[[@LINE+1]]:{{[0-9]+}}: {{index 12|write of 1 bytes at}}
  o->in.name[i] = 'x';
}

struct one { int n; char name[1]; };
struct holds_one { struct one in; int *p; };
WEAVEC_SAFE static void one(struct holds_one *o, int i) {
  // ONE: weavec: pointer-out-of-bounds at {{.*}}nested-arrays.c:[[@LINE+1]]:{{[0-9]+}}: write of 1 bytes at
  o->in.name[i] = 'x';
}

struct none { int n; char name[0]; };
struct holds_none { struct none in; int *p; };
WEAVEC_SAFE static void none(struct holds_none *o, int i) {
  // NONE: weavec: pointer-out-of-bounds at {{.*}}nested-arrays.c:[[@LINE+1]]:{{[0-9]+}}: write of 1 bytes at
  o->in.name[i] = 'x';
}

struct holds_union { union { struct inner in; long l; } u; int *p; };
WEAVEC_SAFE static void in_union(struct holds_union *o, int i) {
  // UNION: weavec: {{index|pointer}}-out-of-bounds at {{.*}}nested-arrays.c:[[@LINE+1]]:{{[0-9]+}}: {{index 12|write of 1 bytes at}}
  o->u.in.name[i] = 'x';
}

WEAVEC_SAFE static void element(struct one *WEAVEC_COUNTED_BY(2) all, int i) {
  struct one own[2] = {all[0], all[1]};
  // ELEMENT: weavec: pointer-out-of-bounds at {{.*}}nested-arrays.c:[[@LINE+1]]:{{[0-9]+}}: write of 1 bytes at
  own[0].name[i] = 'x';
  all[0].n = own[1].n;
}

WEAVEC_SAFE static void put(char *WEAVEC_COUNTED_BY(n) to, int n, int i) {
  if (i < n)
    to[i] = 'x';
}
WEAVEC_SAFE static void passed(struct holds_one *o, int i) {
  // PASSED: weavec: pointer-out-of-bounds at {{.*}}nested-arrays.c:[[@LINE+1]]:{{[0-9]+}}: read of 5 bytes at
  put(o->in.name, i + 1, i);
}

WEAVEC_SAFE static void inner(struct outer *o, int i) {
  struct inner *in = &o->in;
  // INNER: weavec: {{index|pointer}}-out-of-bounds at {{.*}}nested-arrays.c:[[@LINE+1]]:{{[0-9]+}}: {{index 12|write of 1 bytes at}}
  in->name[i] = 'x';
}

WEAVEC_SAFE static void walk(struct outer *o, int i) {
  char *at = &o->in.name[4];
  // WALK: weavec: pointer-out-of-bounds at {{.*}}nested-arrays.c:[[@LINE+1]]:{{[0-9]+}}: write of 1 bytes at
  at[i] = 'x';
}

static struct outer global;
WEAVEC_SAFE static void fixed(void) {
  char *at = global.in.name;
  // FIXED: weavec: pointer-out-of-bounds at {{.*}}nested-arrays.c:[[@LINE+1]]:{{[0-9]+}}: write of 1 bytes at
  at[12] = 'x';
}

WEAVEC_SAFE static void copy(const char *WEAVEC_COUNTED_BY(n) from, int n) {
  // COPY: weavec: {{intra-object-overflow|pointer-out-of-bounds}} at {{.*}}nested-arrays.c:[[@LINE+1]]:{{[0-9]+}}: write of 16 bytes at
  memcpy(global.in.name, from, (size_t)n);
}

struct matrix { int m[2][3]; int after; };
WEAVEC_SAFE static int all_of(struct matrix *x) {
  memset(x->m[0], 0, sizeof x->m);
  int *at = &x->m[0][0];
  for (int i = 0; i < 6; ++i)
    at[i] += i;
  return at[5];
}

// The last member of the last member runs on, over what was allocated.
struct ends { int k; struct one in; };
WEAVEC_SAFE static void fill(struct one *o, struct ends *e, int n) {
  for (int i = 0; i < n; ++i) {
    o->name[i] = 'o';
    e->in.name[i] = 'e';
  }
}

int main(int argc, char **argv) {
  struct outer o = {0};
  struct holds_one one_ = {0};
  struct holds_none none_ = {0};
  struct holds_union union_ = {0};
  struct one all[2] = {{0}};
  switch (argc > 1 ? atoi(argv[1]) : -1) {
  case 0: nested(&o, 12); break;
  case 1: one(&one_, 4); break;
  case 2: none(&none_, 4); break;
  case 3: in_union(&union_, 12); break;
  case 4: element(all, 4); break;
  case 5: passed(&one_, 4); break;
  case 6: inner(&o, 12); break;
  case 7: walk(&o, 8); break;
  case 8: fixed(); break;
  case 9: copy("0123456789abcdef", 16); break;
  default: {
    struct one *msg = calloc(1, sizeof *msg + 16);
    struct ends *ends = calloc(1, sizeof *ends + 16);
    fill(msg, ends, 16);
    struct matrix x = {.after = 1};
    // FINE: oe51
    printf("%c%c%d%d\n", msg->name[15], ends->in.name[15], all_of(&x),
           x.after);
    free(msg);
    free(ends);
    return 0;
  }
  }
  return o.p != 0 || one_.p != 0 || none_.p != 0 || union_.p != 0 ||
         global.p != 0;
}
