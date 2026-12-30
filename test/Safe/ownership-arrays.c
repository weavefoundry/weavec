// RFC 0043 amendment 18: the release of an array of structs with owners. The
// fields of the array's block are its elements', released in a loop, and not
// those of its first element alone.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdio.h>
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

// `for (…) free(a[i].name); free(a);`: each element's owner is released
// once, and the array goes before anything reads it again.
struct entry { char *WEAVEC_OWNED key, *WEAVEC_OWNED value; };
struct table { struct entry *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at; size_t n; };
struct words { char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at; size_t n; };
struct words2 { struct words *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at; size_t n; };
void word_free(char *WEAVEC_OWNED w);
void table_free(struct table *WEAVEC_DROPS t) {
  for (size_t i = 0; i < t->n; i++) {
    free(t->at[i].key);
    free(t->at[i].value);
  }
  free(t->at);
  t->at = NULL;
  t->n = 0;
}
void table_free_loops(struct table *WEAVEC_DROPS t) {
  for (size_t i = 0; i < t->n; i++)
    free(t->at[i].key);
  for (size_t i = 0; i < t->n; i++)
    free(t->at[i].value);
  free(t->at);
  t->at = NULL;
  t->n = 0;
}
void words_free(char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at, size_t n) {
  for (size_t i = 0; i < n; ++i)
    word_free(at[i]);
  free(at);
}
void words_free_back(char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at, size_t n) {
  size_t i = n;
  while (i > 0)
    free(at[--i]);
  free(at);
}
void words_free_while(char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at, size_t n) {
  size_t i = n;
  while (i--)
    free(at[i]);
  free(at);
}
void nested_free(struct words2 *WEAVEC_DROPS w) {
  for (size_t i = 0; i < w->n; i++) {
    for (size_t j = 0; j < w->at[i].n; j++)
      free(w->at[i].at[j]);
    free(w->at[i].at);
  }
  free(w->at);
  w->at = NULL;
  w->n = 0;
}

void kept_array(struct words *w) {
  for (size_t i = 0; i < w->n; i++)
    free(w->at[i]); // expected-error {{'w->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
}
void same_element(struct words *WEAVEC_DROPS w) {
  for (size_t i = 0; i < w->n; i++)
    free(w->at[0]); // expected-error {{owner-slot}}
  free(w->at);
  w->at = NULL;
  w->n = 0;
}
void twice_an_iteration(struct words *WEAVEC_DROPS w) {
  for (size_t i = 0; i < w->n; i++) {
    free(w->at[i]); // expected-error {{owner-slot}}
    free(w->at[i]);
  }
  free(w->at);
  w->at = NULL;
  w->n = 0;
}
void neighbor(struct words *WEAVEC_DROPS w) {
  for (size_t i = 0; i + 1 < w->n; i++) {
    free(w->at[i]); // expected-error {{owner-slot}}
    free(w->at[i + 1]); // expected-error {{owner-slot}}
  }
  free(w->at);
  w->at = NULL;
  w->n = 0;
}
void two_loops(struct table *WEAVEC_DROPS t) {
  for (size_t i = 0; i < t->n; i++)
    free(t->at[i].key); // expected-error {{owner-slot}}
  for (size_t i = 0; i < t->n; i++)
    free(t->at[i].key);
  free(t->at);
  t->at = NULL;
  t->n = 0;
}
void index_reset(struct words *WEAVEC_DROPS w, int c) {
  for (size_t i = 0; i < w->n; i++) {
    free(w->at[i]); // expected-error {{owner-slot}}
    if (c)
      i = 0;
  }
  free(w->at);
  w->at = NULL;
  w->n = 0;
}
void two_steps(struct words *WEAVEC_DROPS w) {
  for (size_t i = 1; i < w->n; i++)
    free(w->at[--i]); // expected-error {{owner-slot}}
  free(w->at);
  w->at = NULL;
  w->n = 0;
}
void read_first(struct words *WEAVEC_DROPS w) {
  for (size_t i = 0; i < w->n; i++)
    free(w->at[i]); // expected-error {{owner-slot}}
  if (w->n && w->at[0])
    puts("read");
  free(w->at);
  w->at = NULL;
  w->n = 0;
}
// (RFC 0043 amendment 129: a release of something else may come between.)
void other_array(struct words *WEAVEC_DROPS w, struct words *WEAVEC_DROPS x) {
  for (size_t i = 0; i < w->n; i++)
    free(w->at[i]);
  free(x->at); // expected-error {{the elements of 'x->at' may still own blocks when 'x->at' is released: 'x->at[i]'}}
  x->at = NULL;
  x->n = 0;
  free(w->at);
  w->at = NULL;
  w->n = 0;
}
void outer_first(struct words2 *WEAVEC_DROPS w) {
  for (size_t i = 0; i < w->n; i++) {
    free(w->at[i].at); // expected-error {{owner-slot}}
    for (size_t j = 0; j < w->at[i].n; j++)
      free(w->at[i].at[j]); // expected-error {{owner-slot}}
  }
  free(w->at);
  w->at = NULL;
  w->n = 0;
}

// Amendment 129: an array in a struct whose block goes, and what may come
// between the loop and that.
struct named {
  char *WEAVEC_OWNED name;
  char *WEAVEC_OWNED at[8];
  int n;
};
void with_others(struct named *WEAVEC_OWNED t) {
  for (int i = 0; i < 8; i++)
    free(t->at[i]);
  free(t->name);
  t->name = NULL;
  t->n = 0;
  free(t);
}
void read_between(struct named *WEAVEC_OWNED t) {
  for (int i = 0; i < 8; i++)
    free(t->at[i]); // expected-error {{owner-slot}}
  free(t->name);
  t->name = NULL;
  puts(t->at[0]);
  free(t);
}
void kept_after(struct named *t) {
  for (int i = 0; i < 8; i++)
    free(t->at[i]); // expected-error {{owner-slot}}
  free(t->name);
  t->name = NULL;
}
// Amendment 136: the count says that they are gone.
void emptied(struct named *t) {
  for (int i = 0; i < 8; i++)
    free(t->at[i]);
  t->n = 0;
}
