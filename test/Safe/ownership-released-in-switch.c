// RFC 0043 amendment 214: the arms of a `switch` release the elements of an array
// and then the array, as other blocks do.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

enum kind { NUMBER, ARRAY, OBJECT };
struct value;
struct member {
  char *WEAVEC_OWNED key;
  struct value *WEAVEC_OWNED value;
};
struct value {
  enum kind kind;
  union {
    long number WEAVEC_WHEN(NUMBER);
    struct {
      struct value *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) items;
      size_t count;
    } array WEAVEC_WHEN(ARRAY);
    struct {
      struct member *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) members;
      size_t count;
    } object WEAVEC_WHEN(OBJECT);
  } as WEAVEC_TAGGED_BY(kind);
};
struct table {
  int state;
  struct member *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) members;
  size_t count;
};
// Each arm releases the elements and then their array.
void value_free(struct value *WEAVEC_OWNED v) {
  if (v == NULL)
    return;
  switch (v->kind) {
  case ARRAY:
    for (size_t i = 0; i < v->as.array.count; i++)
      value_free(v->as.array.items[i]);
    free(v->as.array.items);
    break;
  case OBJECT:
    for (size_t i = 0; i < v->as.object.count; i++) {
      free(v->as.object.members[i].key);
      value_free(v->as.object.members[i].value);
    }
    free(v->as.object.members);
    break;
  default:
    break;
  }
  free(v);
}
// The array goes in another arm, or an element is read before it goes.
void in_another(struct table *t) {
  switch (t->state) {
  case 1:
    for (size_t i = 0; i < t->count; i++)
// expected-error@+1 {{'t->members[i].key' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
      free(t->members[i].key); // bad
    break;
  case 2:
    for (size_t i = 0; i < t->count; i++) {
      free(t->members[i].key);
      value_free(t->members[i].value);
    }
    free(t->members);
    t->members = NULL;
    break;
  default:
    break;
  }
}
int read_after(struct table *t) {
  int c = 0;
  switch (t->state) {
  case 1:
    for (size_t i = 0; i < t->count; i++) {
// expected-error@+1 {{'t->members[i].key' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
      free(t->members[i].key); // bad
// expected-error@+1 {{'t->members[i].value' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
      value_free(t->members[i].value); // bad
    }
    if (t->count > 0 && t->members[0].key != NULL)
      c = t->members[0].key[0];
    free(t->members);
    t->members = NULL;
    t->count = 0;
    break;
  default:
    break;
  }
  return c;
}
// Nor does a label hide what comes next.
void labeled(struct member *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) all, size_t n, int again) {
  if (again)
    goto out;
out:
  for (size_t i = 0; i < n; i++)
    free(all[i].key);
  for (size_t i = 0; i < n; i++)
    value_free(all[i].value);
  free(all);
}
