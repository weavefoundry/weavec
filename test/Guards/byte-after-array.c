// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O2 -fweavec-safe %t/main.c %t/other.c -o %t/fast
// RUN: %t/fast | FileCheck %s
// RUN: not --crash %t/fast array 2>&1 | FileCheck --check-prefix=PAST %s
// RUN: not --crash %t/fast member 2>&1 | FileCheck --check-prefix=PAST %s
// RUN: %weavec_cc -O0 -fweavec-safe %t/main.c %t/other.c -o %t/full
// RUN: %t/full | FileCheck %s
// RUN: not --crash %t/full array 2>&1 | FileCheck --check-prefix=PAST %s
// RUN: not --crash %t/full member 2>&1 | FileCheck --check-prefix=PAST %s

// RFC 0056 amendment 70: a pointer to a member of an array's type that stands
// right after the array is also where the array ends. Its bound holds both.

// CHECK: 1 1 1 1 1 9
// CHECK-NOT: not stopped
// PAST: weavec: {{pointer-out-of-bounds|heap-buffer-overflow|intra-object-overflow}} at {{.*}}other.c:5
// PAST-NOT: not stopped

//--- other.c
#include "other.h"
void increment(unsigned char *p) { ++*p; }
void increment_short(short *p) { ++*p; }
int before(const unsigned char *p) { return p[-1]; }
void set(unsigned char *p, int i) { p[i] = 1; }

//--- other.h
void increment(unsigned char *p);
void increment_short(short *p);
int before(const unsigned char *p);
void set(unsigned char *p, int i);

//--- main.c
#include "other.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct sound {
  int pending;
  unsigned char registers[48];
  unsigned char step;
  unsigned char more;
};
struct inner {
  short s[4];
  short t;
  int x;
};
struct outer {
  int n;
  struct inner in[3];
  int k;
};

int main(int argc, char **argv) {
  struct sound *a = calloc(1, sizeof *a);
  struct sound *b = calloc(3, sizeof *b);
  struct outer *o = calloc(1, sizeof *o);
  struct sound local = {0};
  if (!a || !b || !o)
    abort();
  increment(&a->step);
  increment(&b[2].step);
  increment(&local.step);
  increment(&a->registers[47]);
  increment(&a->more);
  increment_short(&o->in[1].t);
  increment_short(&o->in[1].s[3]);
  a->registers[47] = 9;
  printf("%d %d %d %d %d %d\n", a->step, b[2].step, local.step, a->more,
         o->in[1].t, before(a->registers + 48));
  fflush(stdout);
  if (argc > 1 && argv[1] != NULL) {
    if (strcmp(argv[1], "array") == 0)
      set(a->registers, 49);
    else
      set(&a->step, 1);
    puts("not stopped");
  }
  free(a);
  free(b);
  free(o);
}
