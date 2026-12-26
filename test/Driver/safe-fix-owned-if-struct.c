// RFC 0063 amendment 1: a function that fills in a struct, and leaves nothing
// in it where it fails, as the file that defines it shows: the fixer writes
// with which results it does. One that leaves a part of it is not declared so;
// its caller releases that.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix obj.c main.c -- | FileCheck %s
// RUN: FileCheck %s --check-prefix=HEADER < %t/obj.h
// RUN: FileCheck %s --check-prefix=MAIN < %t/main.c
// RUN: cd %t && %weavec_cc obj.c main.c -o x && ./x | FileCheck %s --check-prefix=RAN
// CHECK: 0 after
// HEADER: int obj_init(struct obj WEAVEC_OWNED_IF(return != 0) *o);
// HEADER: int obj_open(struct obj WEAVEC_OWNED_IF(return >= 0) *o, const char *name);
// HEADER: int obj_part(struct obj *o);
// MAIN: if (!obj_init(&o))
// MAIN-NEXT: return 1;
// MAIN: if (!obj_part(&o))
// MAIN-NEXT: { obj_fini(&o); return 1; }
// RAN: name

// HEADER: int obj_next(struct obj WEAVEC_OWNED_IF(return != 0) *o, int n);

//--- obj.h
#ifndef OBJ_H
#define OBJ_H
struct obj {
  char *a;
  char *b;
};
int obj_init(struct obj *o);
int obj_open(struct obj *o, const char *name);
int obj_part(struct obj *o);
int obj_next(struct obj *o, int n);
void obj_fini(struct obj *o);
#endif
//--- obj.c
#include "obj.h"
#include <stdlib.h>
#include <string.h>
int obj_init(struct obj *o) {
  memset(o, 0, sizeof *o);
  o->a = malloc(4);
  if (!o->a)
    return 0;
  o->b = malloc(4);
  if (!o->b) {
    free(o->a);
    o->a = NULL;
    return 0;
  }
  return 1;
}
int obj_open(struct obj *o, const char *name) {
  o->a = NULL;
  o->b = strdup(name);
  return o->b ? 0 : -1;
}
int obj_next(struct obj *o, int n) {
  o->a = o->b = NULL;
  if (n > 3)
    return 0;
  o->a = strdup("next");
  return o->a != NULL;
}
int obj_part(struct obj *o) {
  o->a = malloc(4);
  o->b = NULL;
  if (!o->a)
    return 0;
  o->b = malloc(4);
  return o->b != NULL;
}
void obj_fini(struct obj *o) {
  free(o->a);
  free(o->b);
  o->a = o->b = NULL;
}
//--- main.c
#include "obj.h"
#include <stdio.h>
#include <stdlib.h>
static int first(void) {
  struct obj o;
  if (!obj_init(&o))
    return 1;
  obj_fini(&o);
  return 0;
}
static int part(void) {
  struct obj o;
  if (!obj_part(&o))
    return 1;
  obj_fini(&o);
  return 0;
}
static int each(void) {
  struct obj o;
  int failed = 0;
  int n = 0;
  while (!failed) {
    if (!obj_next(&o, n++)) {
      failed = 1;
      break;
    }
    obj_fini(&o);
  }
  return n;
}
int main(void) {
  struct obj o;
  if (obj_open(&o, "name") < 0)
    return 1;
  puts(o.b);
  obj_fini(&o);
  return first() + part() + each() - 5;
}
