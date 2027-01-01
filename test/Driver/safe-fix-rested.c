// RFC 0061 amendment 69: an owner that the fixer takes out again, as every
// block that the member is given is a global's, takes with it what was written
// for it: that functions are lent the struct.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix . -- -std=gnu17 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=HEADER < %t/handle.h
// RUN: cd %t && not %weavec check . -- -std=gnu17 | FileCheck %s --check-prefix=CHECK
// FIX: 1 owner withdrawn
// HEADER: struct buf *b;
// HEADER: int handle_size(handle h);
// HEADER-NEXT: int handle_kind(handle h);
// CHECK-NOT: bad-annotation
// CHECK: 'h.b' is released by 'free' and is not an owner
// CHECK: weavec: 1 error
//--- handle.h
#ifndef HANDLE_H
#define HANDLE_H
struct buf {
  int n;
  int kind;
};
typedef struct {
  struct buf *b;
} handle;
handle handle_new(int n);
handle handle_standard(void);
handle handle_error(void);
int handle_size(handle h);
int handle_kind(handle h);
void handle_close(handle h);
#endif
//--- handle.c
#include "handle.h"
#include <stdlib.h>
static struct buf standard = {4, 1};
static struct buf failure = {0, 2};
handle handle_new(int n) {
  static struct buf bufs[4];
  handle h = {&bufs[n & 3]};
  h.b->n = n;
  return h;
}
handle handle_standard(void) {
  handle h = {&standard};
  return h;
}
handle handle_error(void) {
  handle h = {&failure};
  return h;
}
int handle_size(handle h) { return h.b->n; }
int handle_kind(handle h) { return h.b->kind; }
void handle_close(handle h) {
  if (h.b != &standard && h.b != &failure)
    free(h.b);
}
//--- main.c
#include "handle.h"
#include <stdio.h>
int main(void) {
  handle h = handle_new(3);
  printf("%d %d\n", handle_size(h), handle_kind(h));
  handle_close(h);
  return handle_size(handle_standard()) - 4;
}
