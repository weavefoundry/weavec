// What a function stores in a block that it made larger, before the place of
// the old block has it (RFC 0043 amendment 287).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
static size_t len2(size_t n) { return n * 2; }
extern struct tab all;
static size_t len3(size_t n);

struct cell {
  char *WEAVEC_OWNED text;
  char *WEAVEC_OWNED tags[2];
};
struct tree {
  char *WEAVEC_OWNED name;
  struct tree *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) kids;
  size_t count;
};
struct row {
  struct row *WEAVEC_OWNED next;
  struct cell *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) cells;
  size_t count;
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(m) items;
  size_t m;
  struct tree *WEAVEC_OWNED WEAVEC_COUNTED_BY(k) kids;
  size_t k;
};
struct tab {
  struct row * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at;
  size_t n;
};
extern struct tab all;
size_t total(void);
void touch(struct tab *t);
int g1(struct tab *a, size_t i, const char *t) {
  struct row *o = a->at[i];
  if (!o)
    return 0;
  size_t n = o->count;
  struct cell *c = realloc(o->cells, (n + 1) * sizeof *c);
  if (!c)
    return 0;
  c[n] = (struct cell){.text = strdup(t)};
  o->cells = c;
  o->count = n + 1;
  return 1;
}
int g2(struct tab *a, size_t i, const char *t) {
  struct row *o = a->at[i];
  if (!o)
    return 0;
  size_t n = o->count;
  struct cell *c = realloc(o->cells, (n + 1) * sizeof *c);
  if (!c)
    return 0;
  c[n].text = strdup(t);
  c[n].tags[0] = strdup(t);
  c[n].tags[1] = NULL;
  o->cells = c;
  o->count = n + 1;
  return 1;
}
int g3(struct tab *a, size_t i, const char *t) {
  struct row *o = a->at[i];
  if (!o)
    return 0;
  size_t n = o->k;
  struct tree *c = realloc(o->kids, (n + 1) * sizeof *c);
  if (!c)
    return 0;
  c[n].name = strdup(t);
  c[n].kids = NULL;
  c[n].count = 0;
  o->kids = c;
  o->k = n + 1;
  return 1;
}
int b1(struct tab *a, size_t i, const char *t) {
  struct row *o = a->at[i];
  if (!o)
    return 0;
  size_t n = o->m;
// expected-error@+1 {{'o->items' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  char **c = realloc(o->items, (n + 1) * sizeof *c);
  if (!c)
    return 0;
  c[n] = strdup(o->items[0]);
  o->items = c;
  o->m = n + 1;
  return 1;
}
int b2(struct tab *a, size_t i, const char *t) {
  struct row *o = a->at[i];
  if (!o)
    return 0;
  size_t n = o->m;
// expected-error@+1 {{'o->items' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  char **c = realloc(o->items, (n + 1) * sizeof *c);
  if (!c)
    return 0;
  c[n] = strdup(t);
  touch(a);
// expected-error@+1 {{'o' was taken from 'a' before the call to 'touch', which may release or replace what 'a' owns [weavec-safe:stale-borrow]}}
  o->items = c;
  o->m = n + 1;
  return 1;
}
int b3(struct tab *a, size_t i, const char *t) {
  struct row *o = a->at[i];
  if (!o)
    return 0;
  size_t n = o->m;
// expected-error@+1 {{'o->items' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  char **c = realloc(o->items, (n + 1) * sizeof *c);
  if (!c)
    return 0;
  if (!t)
// expected-error@+1 {{returning while 'c' may still own its block [weavec-safe:owner-leak]}}
    return 0;
  c[n] = strdup(t);
  o->items = c;
  o->m = n + 1;
  return 1;
}
int b4(struct tab *a, size_t i, size_t j, const char *t) {
  struct row *o = a->at[i];
  if (!o)
    return 0;
  size_t n = o->m;
// expected-error@+1 {{'o->items' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  char **c = realloc(o->items, (n + 1) * sizeof *c);
  if (!c)
    return 0;
  c[n] = a->at[j]->items[0];
  a->at[j]->items[0] = NULL;
  o->items = c;
  o->m = n + 1;
  return 1;
}
int b5(struct tab *a, size_t i, struct row *r) {
  struct row *o = a->at[i];
  if (!o)
    return 0;
  size_t n = o->m;
// expected-error@+1 {{'o->items' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  char **c = realloc(o->items, (n + 1) * sizeof *c);
  if (!c)
    return 0;
  c[n] = NULL;
// expected-error@+1 {{'c' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  c = r->items;
  c[0] = NULL;
  o->items = c;
  o->m = n + 1;
// expected-error@+1 {{'r->items' is left moved when 'b5' returns [weavec-safe:owner-moved]}}
  return 1;
}
int b6(size_t i, const char *t) {
  struct row *o = all.at[i];
  if (!o)
    return 0;
  size_t n = o->m;
// expected-error@+1 {{'o->items' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  char **c = realloc(o->items, (n + 1) * sizeof *c);
  if (!c)
    return 0;
  c[n] = malloc(total());
  o->items = c;
  o->m = n + 1;
  return 1;
}
static size_t len3(size_t n) { return all.n + n; }
int g4(size_t i, const char *t) {
  struct row *o = all.at[i];
  if (!o)
    return 0;
  size_t n = o->m;
  char **c = realloc(o->items, (n + 1) * sizeof *c);
  if (!c)
    return 0;
  c[n] = malloc(len2(n));
  o->items = c;
  o->m = n + 1;
  return 1;
}
int b7(size_t i, const char *t) {
  struct row *o = all.at[i];
  if (!o)
    return 0;
  size_t n = o->m;
// expected-error@+1 {{'o->items' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  char **c = realloc(o->items, (n + 1) * sizeof *c);
  if (!c)
    return 0;
  c[n] = malloc(len3(n));
  o->items = c;
  o->m = n + 1;
  return 1;
}
