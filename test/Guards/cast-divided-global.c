// RFC 0054, amendment 57: a pool of code that is not safe gives out parts of a
// static array of bytes, as it may of a block.
//
// RUN: split-file %s %t
// RUN: %weavec_cc -O2 -c %t/pool.c -o %t/pool.o
// RUN: %weavec_cc -O2 -fweavec-safe %t/safe.c %t/pool.o -o %t/fast
// RUN: %weavec_cc -fweavec-safe %t/safe.c %t/pool.o -o %t/plain
// RUN: %t/fast | FileCheck %s
// RUN: %t/plain | FileCheck %s
// RUN: not --crash %t/fast past 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: not --crash %t/plain past 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: not --crash %t/fast large 2>&1 | FileCheck %s --check-prefix=LARGE
// CHECK: 9 5 2
// PAST: weavec: pointer-out-of-bounds at {{.*}}safe.c
// LARGE: weavec: bad-cast at {{.*}}safe.c{{.*}} is not a 'struct large'

//--- pool.h
#include <stddef.h>
void *pool_take(size_t size);

//--- pool.c
#include "pool.h"
static _Alignas(16) unsigned char room[4096];
static size_t at;
void *pool_take(size_t size) {
  void *p = room + at;
  at += (size + 15) & ~(size_t)15;
  return p;
}

//--- safe.c
#include "pool.h"
#include <stdio.h>
struct node {
  int value;
  struct node *next;
};
struct pair {
  double d;
  const char *name;
};
struct large {
  struct node *nodes[1024];
};
int main(int argc, char **argv) {
  (void)argv;
  struct node *a = pool_take(sizeof *a);
  *a = (struct node){9, NULL};
  struct pair *pairs = pool_take(4 * sizeof *pairs);
  pairs[3] = (struct pair){5, "x"};
  struct node *b = pool_take(sizeof *b);
  *b = (struct node){2, a};
  printf("%d %.0f %d\n", b->next->value, pairs[3].d, b->value);
  if (argc == 2 && argv[1][0] == 'p')
    pairs[argc * 200].d = 1;
  if (argc == 2) {
    struct large *l = pool_take(sizeof *l);
    l->nodes[0] = a;
  }
}
