// RFC 0042 amendment 41: a block goes into a struct that was just zeroed, whose
// count is 0, and is tested there.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
/* The count is set after the test for null, on a struct that was just zeroed.
 * The note names two rewrites, and neither is the one that works. */
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) items;
  size_t capacity;
};
bool vec_init(struct vec *v) {
  *v = (struct vec){0};
  v->items = calloc(512, sizeof *v->items);
  if (!v->items)
    return false;
  v->capacity = 512;
  return true;
}
bool vec_later(struct vec *v) {
  v->items = calloc(512, sizeof *v->items);
  if (!v->items)
    return false;
// expected-error@+1 {{'capacity' bounds 'items' and is assigned without it [weavec-safe:counted-pair]}}
  v->capacity = 512;
  return true;
}
bool vec_some(struct vec *v, size_t n) {
  *v = (struct vec){.capacity = n};
  v->items = calloc(512, sizeof *v->items);
  if (!v->items)
    return false;
  v->capacity = 512;
  return true;
}
