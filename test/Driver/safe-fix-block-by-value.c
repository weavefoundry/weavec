// RFC 0061 amendment 70: a list that is passed by value, with its two ends in
// a struct, in two files, as the instructions of a compiler are.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix . -- -std=gnu17 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=HEADER < %t/block.h
// RUN: FileCheck %s --check-prefix=SOURCE < %t/block.c
// RUN: cd %t && %weavec check . -- -std=gnu17 | FileCheck %s --check-prefix=CHECK
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %t/main.c %t/block.c -o %t/prog
// RUN: %t/prog | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -std=gnu17 -fweavec-safe-checks=full %t/main.c %t/block.c -o %t/full
// RUN: %t/full | FileCheck %s --check-prefix=OUT
// FIX: weavec: fix: nothing is left
// CHECK: weavec: no errors
// HEADER: struct inst *WEAVEC_OWNED first;
// HEADER-NEXT: struct inst *last;
// HEADER: block block_join(block a, block b);
// HEADER-NEXT: int block_count(block WEAVEC_BORROWED b);
// SOURCE: struct inst *WEAVEC_OWNED next;
// SOURCE-NEXT: struct inst *prev;
// SOURCE: struct inst *bound_by;
// SOURCE: static block inst_block(struct inst *WEAVEC_OWNED i) {
// SOURCE: static struct inst *WEAVEC_OWNED block_take_last(block *b) {
// OUT: 1
// OUT-NEXT: 3 0
// OUT-NEXT: 1
//--- block.h
#ifndef BLOCK_H
#define BLOCK_H
struct inst;
typedef struct {
  struct inst *first;
  struct inst *last;
} block;
block gen(int op);
block block_join(block a, block b);
int block_count(block b);
void block_bind(block binder, block body);
int block_is_bound(block b);
int block_is_single(block b);
void block_free(block b);
#endif
//--- block.c
#include "block.h"
#include <stdlib.h>
struct inst {
  struct inst *next;
  struct inst *prev;
  // (The instruction that declares what this one uses, itself or another.)
  struct inst *bound_by;
  int op;
};
static struct inst *inst_new(int op) {
  struct inst *i = calloc(1, sizeof *i);
  if (i == NULL)
    abort();
  i->op = op;
  return i;
}
static block inst_block(struct inst *i) {
  block b = {i, i};
  return b;
}
block gen(int op) { return inst_block(inst_new(op)); }
static struct inst *block_take_last(block *b) {
  struct inst *i = b->last;
  if (i == NULL)
    return NULL;
  if (i->prev) {
    i->prev->next = i->next;
    b->last = i->prev;
    i->prev = NULL;
  } else {
    b->first = NULL;
    b->last = NULL;
  }
  return i;
}
void block_bind(block binder, block body) {
  for (struct inst *i = body.first; i; i = i->next)
    if (i->bound_by == NULL)
      i->bound_by = binder.first;
}
int block_is_bound(block b) { return b.first && b.first->bound_by; }
int block_is_single(block b) { return b.first && b.first == b.last; }
block block_join(block a, block b) {
  block c = a;
  if (c.last) {
    c.last->next = b.first;
    if (b.first)
      b.first->prev = c.last;
    if (b.last)
      c.last = b.last;
  } else {
    if (c.first)
      abort();
    c = b;
  }
  return c;
}
int block_count(block b) {
  int n = 0;
  for (struct inst *i = b.first; i; i = i->next)
    n++;
  return n;
}
void block_free(block b) {
  struct inst *i;
  while ((i = block_take_last(&b)) != NULL)
    free(i);
  if (b.first)
    abort();
}
//--- main.c
#include "block.h"
#include <stdio.h>
int main(void) {
  block b = gen(1);
  printf("%d\n", block_is_single(b));
  b = block_join(b, gen(2));
  b = block_join(b, gen(3));
  printf("%d %d\n", block_count(b), block_is_single(b));
  block user = gen(4);
  block_bind(b, user);
  printf("%d\n", block_is_bound(user));
  block_free(user);
  block_free(b);
  return 0;
}
