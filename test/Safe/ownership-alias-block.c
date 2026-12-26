// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RFC 0043 amendment 154: an argument that points into a block that another
// argument owns, given to a function that may release the block.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct vec {
  long *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) items;
  size_t cap;
};
struct text {
  char *WEAVEC_OWNED first;
  char *WEAVEC_OWNED second;
  int n;
};
struct node {
  char *WEAVEC_OWNED name;
  struct node *WEAVEC_OWNED next;
};

// Of functions of other files, only what they declare is known.
void push(struct vec *v, const long *x);
void look(const struct vec *v, const long *x);
void store(struct vec *WEAVEC_PRESERVES v, const long *x);
void push_own(struct vec *v) {
  push(v, &v->items[1]); // expected-error {{'&v->items[1]' points into what 'v' owns, and 'push' may release that through argument 1 [weavec-safe:call-alias]}}
}
void push_local(struct vec *v) {
  const long *p = v->items;
  push(v, p); // expected-error {{'p' points into what 'v' owns}}
}
void push_copy(struct vec *v) {
  const long x = v->items[1];
  push(v, &x);
}
void not_released(struct vec *v) {
  look(v, v->items);
  store(v, v->items);
}

// Of the file's own, what they release.
static void set(struct text *t, const char *to) {
  free(t->first);
  t->first = strdup(to);
  if (!t->first)
    abort();
}
static void count(struct text *t, const char *of) { t->n += (int)strlen(of); }
static void clear(struct text *t, int *n) {
  free(t->first);
  t->first = NULL;
  ++*n;
}
void set_to_itself(struct text *t) {
  set(t, t->first); // expected-error {{'t->first' points into what 't' owns, and 'set' may release that through argument 1}}
}
void other_blocks(struct text *t) {
  set(t, t->second);
  count(t, t->first);
  clear(t, &t->n);
  printf("%s %d\n", t->first, t->n);
}
static void rename_all(struct node *l, const char *to) {
  for (; l; l = l->next) {
    char *c = strdup(to);
    if (!c)
      abort();
    free(l->name);
    l->name = c;
  }
}
void rename_as_first(struct node *l) {
  rename_all(l, l->name); // expected-error {{'l->name' points into what 'l' owns}}
}

// A pointer read from a place that only refers, with or without a local.
struct obj {
  struct obj *WEAVEC_OWNED next;
  struct obj *other;
};
struct heap {
  struct obj *WEAVEC_OWNED objects;
  struct obj **WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) gray;
  struct obj *last;
  size_t capacity, count;
};
void mark_parts(struct heap *h, const struct obj *o);
void merge(struct obj *a, struct obj *b);
void mark_all(struct heap *h) {
  while (h->count > 0)
    mark_parts(h, h->gray[--h->count]);
  mark_parts(h, h->last);
  mark_parts(h, h->objects); // expected-error {{'h->objects' and 'h' overlap}}
  merge(h->last, h->last); // expected-error {{'h->last' and 'h->last' overlap}}
}
