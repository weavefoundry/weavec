// RFC 0061 amendment 77: what releases a value with a count of its owners
// is the program's own function, and never 'free'; and a release that the
// program writes through a wrapper of 'free' is one.
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/main.c %t/value.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/value.c --check-prefix=VALUE_C
// RUN: FileCheck %s --input-file=%t/value.h --check-prefix=VALUE_H
// RUN: %weavec_cc -O1 -fno-weavec %t/main.c %t/value.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/main.c %t/value.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}3 2{{$}}
// OUT-NEXT: {{^}}-1{{$}}
// OUT-NEXT: {{^}}0{{$}}
// OUT-NEXT: {{^}}1 2 two{{$}}
// OUT-NEXT: {{^}}0{{$}}
// VALUE_H: int WEAVEC_REFCOUNT refs;
// VALUE_H: void value_drop(struct value *WEAVEC_OWNED v);
// VALUE_C: int array_set(struct array *a, size_t at, struct value *WEAVEC_OWNED v) {
// VALUE_C-NOT: {{[^x]}}free(v)
// VALUE_C: value_drop(a->items[at]);
// VALUE_C-NEXT: a->items[at] = v;
// VALUE_C: int array_push(struct array *a, struct value *WEAVEC_OWNED v) {
// VALUE_C-NOT: {{[^x]}}free(v)
// VALUE_C: value_drop(v);
// VALUE_C: return 0;
//--- value.h
#include <stddef.h>
struct value {
  int refs;
  char *text;
};
struct array {
  struct value **items;
  size_t count;
};
struct value *value_new(const char *text);
struct value *value_ref(struct value *v);
void value_drop(struct value *v);
// Takes the share of `v`, whether it succeeds or not.
int array_set(struct array *a, size_t at, struct value *v);
int array_push(struct array *a, struct value *v);
void array_clear(struct array *a);
void xfree(void *block);
//--- main.c
#include <stdio.h>
#include "value.h"
int main(void) {
  struct array a = {NULL, 0};
  struct value *one = value_new("one");
  if (!one) return 1;
  array_push(&a, value_ref(one));
  array_push(&a, one);
  array_push(&a, value_new("two"));
  printf("%zu %d\n", a.count, a.items[0]->refs);
  printf("%d\n", array_set(&a, 7, value_ref(a.items[2])));
  printf("%d\n", array_set(&a, 1, value_ref(a.items[2])));
  printf("%d %d %s\n", a.items[0]->refs, a.items[2]->refs, a.items[1]->text);
  array_clear(&a);
  printf("%zu\n", a.count);
}
//--- value.c
#include <stdlib.h>
#include <string.h>
#include "value.h"
void xfree(void *block) { free(block); }
struct value *value_new(const char *text) {
  struct value *v = malloc(sizeof *v);
  if (!v) return NULL;
  v->refs = 1;
  v->text = strdup(text);
  return v;
}
struct value *value_ref(struct value *v) {
  v->refs++;
  return v;
}
void value_drop(struct value *v) {
  if (v && --v->refs == 0) {
    xfree(v->text);
    xfree(v);
  }
}
int array_set(struct array *a, size_t at, struct value *v) {
  if (!v) return -1;
  if (at >= a->count) {
    value_drop(v);
    return -1;
  }
  value_drop(a->items[at]);
  a->items[at] = v;
  return 0;
}
int array_push(struct array *a, struct value *v) {
  struct value **grown;
  if (!v) return -1;
  grown = realloc(a->items, (a->count + 1) * sizeof *grown);
  if (!grown) {
    value_drop(v);
    return -1;
  }
  a->items = grown;
  a->items[a->count++] = v;
  return 0;
}
void array_clear(struct array *a) {
  for (size_t i = 0; i < a->count; i++) value_drop(a->items[i]);
  xfree(a->items);
  a->items = NULL;
  a->count = 0;
}
