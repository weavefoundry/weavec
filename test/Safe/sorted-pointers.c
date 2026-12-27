// RFC 0054 amendment 23: a `void *` converts to a pointer to pointers, a
// check when it runs (a comparator's `const char *const *`, a wrapper of an
// allocation); and `qsort` reorders whole elements that hold pointers.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <weavec.h>

struct entry { char *WEAVEC_OWNED name; long order; };
struct table { size_t used; const char *names[8]; struct entry entries[4]; };

static int by_string(const void *a, const void *b) {
  return strcmp(*(const char *const *)a, *(const char *const *)b);
}
static int by_entry(const void *a, const void *b) {
  const struct entry *const *x = a, *const *y = b;
  return strcmp((*x)->name, (*y)->name);
}
static int by_order(const void *a, const void *b) {
  const struct entry *x = a, *y = b;
  return x->order < y->order ? -1 : x->order > y->order;
}
void strings(const char **WEAVEC_COUNTED_BY(n) v, size_t n) {
  qsort(v, n, sizeof *v, by_string);
}
void entries(struct entry *WEAVEC_COUNTED_BY(n) v, size_t n) {
  if (n > 1)
    qsort(v, n, sizeof(struct entry), by_order);
}
void references(struct entry **WEAVEC_COUNTED_BY(n) v, size_t n) {
  qsort(v, n, sizeof *v, by_entry);
}
void members(struct table *t) {
  qsort(t->names, 8, sizeof t->names[0], by_string);
  qsort(t->entries, 4, sizeof t->entries[0], by_order);
}
int listed(const char *const *WEAVEC_COUNTED_BY(n) v, size_t n,
           const char *key) {
  const char *const *at = bsearch(&key, v, n, sizeof *v, by_string);
  return at != NULL && **at != 0;
}

struct list {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) items;
  size_t cap;
};
void *WEAVEC_OWNED WEAVEC_SIZED_BY(size)
xrealloc(void *WEAVEC_OWNED block, size_t size) {
  void *grown = realloc(block, size);
  if (grown == NULL)
    exit(1);
  return grown;
}
void grow(struct list *l, size_t cap) {
  l->items = xrealloc(l->items, cap * sizeof *l->items);
  l->cap = cap;
}

// Elements that are not whole objects: halves of a pointer, the members of
// a struct as one array, a size nothing is known of, a count in its place.
void halves(char **WEAVEC_COUNTED_BY(n) v, size_t n) {
  qsort(v, n * 2, sizeof *v / 2, by_string); // expected-error {{[weavec-safe:pointer-bytes]}}
}
void apart(struct entry *WEAVEC_COUNTED_BY(n) v, size_t n) {
  qsort(v, n * 2, sizeof(char *), by_string); // expected-error {{[weavec-safe:pointer-bytes]}}
}
void sized(struct entry *WEAVEC_COUNTED_BY(n) v, size_t n, size_t each) {
  qsort(v, n, each, by_order); // expected-error {{[weavec-safe:pointer-bytes]}}
}
void swapped(char **WEAVEC_COUNTED_BY(n) v, size_t n) {
  qsort(v, sizeof *v, n, by_string); // expected-error {{[weavec-safe:pointer-bytes]}}
}
// Other bytes than its own; its address given to code that says other things
// of the pointers there.
void filled(char **WEAVEC_COUNTED_BY(n) v, size_t n) {
  (void)read(0, v, n * sizeof *v); // expected-error {{[weavec-safe:pointer-bytes]}}
}
void keep(const char *WEAVEC_NULL_TERMINATED *v);
void address(struct table *t) {
  keep(t->names); // expected-error {{[weavec-safe:field-address]}}
}
// A pointer to pointers from one of another type, without a `void *`.
char **between(long **v WEAVEC_LIFETIMEBOUND) {
  return (char **)v; // expected-error {{[weavec-safe:pointer-cast]}}
}
void released(struct table *t) {
  free(t->entries[0].name); // expected-error {{[weavec-safe:owner-slot]}}
  qsort(t->entries, 4, sizeof t->entries[0], by_order);
  t->entries[0].name = NULL;
}
