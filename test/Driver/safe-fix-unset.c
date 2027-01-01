// RFC 0061 amendment 72: a release is written before a member is stored over
// only if each function that makes such an object sets the member, or zeroes
// the object, also where an allocator of the program's own makes it.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix . -- -std=gnu11 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=UNIT < %t/unit.c
// RUN: cd %t && %weavec check . -- -std=gnu11 | FileCheck %s --check-prefix=CHECK
// FIX: weavec: fix: nothing is left
// CHECK: weavec: no errors
//
// UNIT: u->n = u->up->n + 1;
// UNIT-NEXT: u->code = strdup(s);
// UNIT: t->n++;
// UNIT-NEXT: free(t->text);
// UNIT-NEXT: t->text = strdup(s);
// UNIT: t->n++;
// UNIT-NEXT: free(t->name);
// UNIT-NEXT: t->name = strdup(s);
//--- mem.h
#include <stddef.h>
void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t size);
//--- mem.c
#include <stdlib.h>
#include "mem.h"
void *xmalloc(size_t n) {
  void *p = malloc(n);
  if (!p) abort();
  return p;
}
void *xcalloc(size_t n, size_t size) {
  void *p = calloc(n, size);
  if (!p) abort();
  return p;
}
//--- unit.c
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "mem.h"

// made with xmalloc: 'code' is not set before compile() stores there
struct unit { int n; char *code; struct unit *up; };
// made with xcalloc
struct note { int n; char *text; };
// made with xmalloc, and each member is set
struct item { int n; char *name; };
static void compile(struct unit *u, const char *s) {
  if (u->up) u->n = u->up->n + 1;
  u->code = strdup(s);
}
struct unit *unit_new(struct unit *up, const char *s) {
  struct unit *u = xmalloc(sizeof(struct unit));
  u->up = up;
  u->n = 0;
  compile(u, s);
  return u;
}
void unit_free(struct unit *u) { free(u->code); free(u); }
struct note *note_new(void) {
  struct note *t = xcalloc(1, sizeof *t);
  return t;
}
void note_set(struct note *t, const char *s) {
  if (t->n > 3) return;
  t->n++;
  t->text = strdup(s);
}
void note_free(struct note *t) { free(t->text); free(t); }
struct item *item_new(void) {
  struct item *t = xmalloc(sizeof *t);
  t->n = 0;
  t->name = NULL;
  return t;
}
void item_set(struct item *t, const char *s) {
  if (t->n > 3) return;
  t->n++;
  t->name = strdup(s);
}
void item_free(struct item *t) { free(t->name); free(t); }
int main(void) {
  struct unit *u = unit_new(NULL, "a");
  struct note *n = note_new();
  struct item *i = item_new();
  note_set(n, "x"); note_set(n, "y");
  item_set(i, "x"); item_set(i, "y");
  printf("%s %s %s\n", u->code, n->text, i->name);
  unit_free(u); note_free(n); item_free(i);
}
