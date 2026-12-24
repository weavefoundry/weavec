// RFC 0043 amendment 18: the release of an array of structs with owners. The
// fields of the array's block are its elements', released in a loop, and not
// those of its first element alone.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct item { char *WEAVEC_OWNED name; int count; };
struct inventory {
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) items;
  size_t length, capacity;
};
void item_drop(struct item *WEAVEC_DROPS it);

void in_a_loop(struct inventory *WEAVEC_DROPS v) {
  for (size_t i = 0; i < v->length; i++) {
    free(v->items[i].name);
    v->items[i].name = NULL;
  }
  free(v->items);
  v->items = NULL;
  v->length = v->capacity = 0;
}
void from_the_end(struct inventory *WEAVEC_DROPS v) {
  while (v->length) {
    v->length--;
    free(v->items[v->length].name);
    v->items[v->length].name = NULL;
  }
  free(v->items);
  v->items = NULL;
  v->capacity = 0;
}
void by_a_helper(struct inventory *WEAVEC_DROPS v) {
  for (size_t i = 0; i < v->length; i++)
    item_drop(&v->items[i]);
  free(v->items);
  v->items = NULL;
  v->length = v->capacity = 0;
}
void through_a_borrow(struct inventory *WEAVEC_DROPS v) {
  for (size_t i = 0; i < v->length; i++) {
    struct item *it = &v->items[i];
    free(it->name);
    it->name = NULL;
  }
  free(v->items);
  v->items = NULL;
  v->length = v->capacity = 0;
}
void of_a_local(struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) items, size_t n) {
  for (size_t i = 0; i < n; i++)
    item_drop(&items[i]);
  free(items);
}
void clear(struct inventory *v);
void by_a_call(struct inventory *WEAVEC_DROPS v) {
  clear(v);
  free(v->items);
  v->items = NULL;
  v->length = v->capacity = 0;
}
int never_filled(size_t n) {
  struct item *items = calloc(n, sizeof *items);
  char *other = malloc(n);
  if (!items || !other) {
    free(items);
    free(other);
    return -1;
  }
  free(items);
  free(other);
  return 0;
}

// Elements the function never looks at are a leak.
// CHECK: error: the elements of 'v->items' may still own blocks when 'v->items' is released: 'v->items[i].name'
// CHECK: note: release each element's first: 'free(v->items[i].name); v->items[i].name = NULL;' for every 'i'
void forgotten(struct inventory *WEAVEC_DROPS v) {
  free(v->items); // expected-error {{the elements of 'v->items' may still own blocks when 'v->items' is released: 'v->items[i].name' [weavec-safe:owner-leak]}}
  v->items = NULL;
  v->length = v->capacity = 0;
}
struct two {
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) a;
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) b;
  size_t n;
};
void one_of_two(struct two *WEAVEC_OWNED t) {
  if (!t)
    return;
  for (size_t i = 0; i < t->n; i++)
    item_drop(&t->a[i]);
  free(t->a);
  free(t->b); // expected-error {{the elements of 't->b' may still own blocks when 't->b' is released: 't->b[i].name' [weavec-safe:owner-leak]}}
  free(t);
}
// One struct is not an array.
struct holder { struct item *WEAVEC_OWNED it; };
void one(struct holder *WEAVEC_DROPS h) {
  free(h->it); // expected-error {{'h->it->name' may still own its block when 'h->it' is released [weavec-safe:owner-leak]}}
  h->it = NULL;
}
