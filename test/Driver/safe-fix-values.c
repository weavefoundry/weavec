// RFC 0064 amendment 15 and RFC 0061 amendment 69: an opaque value that is a
// number or a share of a string, as a dynamic language's are, in three files:
// the tags are declared after the union, the helpers that count are given the
// address of a part, and what only looks at a value is found in another file.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix . -- -std=gnu17 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=HEADER < %t/value.h
// RUN: FileCheck %s --check-prefix=SOURCE < %t/value.c
// RUN: cd %t && %weavec check . -- -std=gnu17 | FileCheck %s --check-prefix=CHECK
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %t/main.c %t/value.c -o %t/prog
// RUN: %t/prog | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -std=gnu17 -fweavec-safe-checks=full %t/main.c %t/value.c -o %t/full
// RUN: %t/full | FileCheck %s --check-prefix=OUT
// FIX: weavec: fix: nothing is left
// CHECK: weavec: no errors
// HEADER: struct text *WEAVEC_OWNED ptr WEAVEC_WHEN(2);
// HEADER: double number WEAVEC_WHEN(1);
// HEADER: } u WEAVEC_TAGGED_BY(kind);
// HEADER: value value_copy(value WEAVEC_BORROWED v);
// HEADER: void value_free(value v);
// HEADER: int value_is_text(value WEAVEC_BORROWED v);
// SOURCE: int WEAVEC_REFCOUNT refs;
// SOURCE: count_down(struct count *WEAVEC_OWNED_IF(return == 0) c)
// The program's own releases stay.
// SOURCE: free(t->bytes);
// SOURCE-NEXT: free(t);
// OUT: text of 5
// OUT-NEXT: text of 5
// OUT-NEXT: 2.5
//--- value.h
#ifndef VALUE_H
#define VALUE_H
#include <stddef.h>
struct text;
typedef struct {
  unsigned char kind;
  union {
    struct text *ptr;
    double number;
  } u;
} value;
value value_number(double d);
value value_string(const char *s);
value value_copy(value v);
void value_free(value v);
int value_is_text(value v);
double value_double(value v);
size_t value_length(value v);
#endif
//--- value.c
#include "value.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
enum { KIND_NULL, KIND_NUMBER, KIND_TEXT };
struct count {
  int refs;
};
struct text {
  struct count count;
  size_t length;
  char *bytes;
};
static int count_down(struct count *c) {
  c->refs--;
  return c->refs == 0;
}
static struct text *text_of(value v) {
  assert(v.kind == KIND_TEXT);
  return (struct text *)v.u.ptr;
}
value value_number(double d) {
  value v = {KIND_NUMBER, {NULL}};
  v.u.number = d;
  return v;
}
value value_string(const char *s) {
  struct text *t = calloc(1, sizeof *t);
  if (t == NULL)
    abort();
  t->count.refs = 1;
  t->length = strlen(s);
  t->bytes = strdup(s);
  value v = {KIND_TEXT, {t}};
  return v;
}
value value_copy(value v) {
  if (v.kind == KIND_TEXT)
    v.u.ptr->count.refs++;
  return v;
}
void value_free(value v) {
  if (v.kind == KIND_TEXT) {
    struct text *t = text_of(v);
    if (count_down(&t->count)) {
      free(t->bytes);
      free(t);
    }
  }
}
int value_is_text(value v) { return v.kind == KIND_TEXT; }
double value_double(value v) { return v.kind == KIND_NUMBER ? v.u.number : 0; }
size_t value_length(value v) {
  return v.kind == KIND_TEXT ? text_of(v)->length : 0;
}
//--- main.c
#include "value.h"
#include <stdio.h>
static void show(value v) {
  if (value_is_text(v))
    printf("text of %zu\n", value_length(v));
  else
    printf("%g\n", value_double(v));
}
int main(void) {
  value a = value_string("hello");
  value b = value_copy(a);
  show(a);
  value_free(a);
  show(b);
  value_free(b);
  value n = value_number(2.5);
  show(n);
  value_free(n);
  return 0;
}
