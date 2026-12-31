// RFC 0043, amendment 299: 'realloc' as one arm of '?:'; RFC 0041, amendment
// 47: a comparison looks at no byte.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct table {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) items;
  size_t cap;
};
struct ticker {
  struct ticker *other;
};
bool is_same(void *arg, struct ticker *t) { return arg == t; }
bool is_other(struct ticker *t, const void *arg) { return t != arg; }
int a1(struct table *t) {
  size_t cap = t->cap ? 2 * t->cap : 8;
  int *items = cap < 65536 ? realloc(t->items, cap * sizeof *items) : NULL;
  if (!items)
    return -1;
  t->items = items;
  t->cap = cap;
  return 0;
}
int a2(struct table *t, bool big) {
  size_t cap = 2 * t->cap + 1;
  int *items;
  items = big ? NULL : realloc(t->items, cap * sizeof *items);
  if (items == NULL) {
    free(t->items);
    t->items = NULL;
    t->cap = 0;
    return -1;
  }
  t->items = items;
  t->cap = cap;
  return 0;
}
int b1(struct table *t) {
  size_t cap = 2 * t->cap + 1;
  int *items = cap < 65536 ? realloc(t->items, cap * sizeof *items) : NULL;
  if (items) {
    free(items);
// expected-error@+1 {{'t->items' is left moved when 'b1' returns [weavec-safe:owner-moved]}}
    return -1;
  }
  return 0;
}
int b2(struct table *t) {
  size_t cap = 2 * t->cap + 1;
  int *items = cap < 65536 ? realloc(t->items, cap * sizeof *items) : NULL;
// expected-error@+1 {{'t->items' is used before 'items', the result of 'realloc', was tested: the call released 't->items' if 'items' is not null [weavec-safe:owner-moved]}}
  free(t->items);
  t->items = items;
  t->cap = cap;
  return 0;
}
int b3(struct table *t) {
  size_t cap = 2 * t->cap + 1;
  int *spare = malloc(4);
  int *items = cap < 65536 ? realloc(t->items, cap * sizeof *items) : spare;
  if (!items)
// expected-error@+2 {{returning while 'spare' may still own its block [weavec-safe:owner-leak]}}
// expected-error@+1 {{'t->items' is left moved when 'b3' returns [weavec-safe:owner-moved]}}
    return -1;
// expected-error@+1 {{'t->items' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  t->items = items;
  t->cap = cap;
// expected-error@+1 {{returning while 'spare' may still own its block [weavec-safe:owner-leak]}}
  return 0;
}
