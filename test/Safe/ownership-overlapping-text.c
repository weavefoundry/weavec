// RFC 0043 amendment 261: a function that is given an object and a pointer to
// numbers or text in a block that the object owns.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct buf {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int len, cap;
};
struct obj {
  char *WEAVEC_OWNED name;
  char *WEAVEC_OWNED alt;
  struct buf b;
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) v;
  int n;
};
static void name(struct obj *t, const char *s) {
  char *n = strdup(s);
  if (!n)
    abort();
  free(t->name);
  t->name = n;
}
static void name2(struct obj *t, const char *s) {
  free(t->name);
  t->name = strdup(s);
}
static void name3(struct obj *t, const char *s) {
  if (t->name && !strcmp(t->name, s))
    return;
  free(t->name);
  t->name = strdup(s);
}
static void grow(struct buf *b, int need) {
  if (b->cap >= need)
    return;
  int cap = need * 2;
  char *at = realloc(b->at, (size_t)cap);
  if (!at)
    abort();
  b->at = at;
  b->cap = cap;
}
static void put(struct buf *b, const char *WEAVEC_COUNTED_BY(n) s, int n) {
  grow(b, b->len + n);
  for (int i = 0; i < n; i++)
    b->at[b->len++] = s[i];
}
static void put2(struct buf *b, const char *WEAVEC_COUNTED_BY(n) s, int n) {
  if (n < 1)
    return;
  char c = s[0];
  grow(b, b->len + n);
  b->at[b->len++] = c;
}
static void push(struct obj *o, const int *p) {
  int x = *p;
  int *v = realloc(o->v, sizeof *v * (size_t)(o->n + 1));
  if (!v)
    abort();
  v[o->n] = x;
  o->v = v;
  o->n++;
}
static void push2(struct obj *o, const int *p) {
  int *v = realloc(o->v, sizeof *v * (size_t)(o->n + 1));
  if (!v)
    abort();
  o->v = v;
  o->n++;
  o->v[o->n - 1] = *p;
}
static void both(struct obj *o, const char *s) {
  name(o, s);
  name2(o, "x");
}
static void both2(struct obj *o, const char *s) {
  name(o, s);
  name(o, s);
}
void t1(struct obj *a) { name(a, a->name); }
void t2(struct obj *a) { name(a, a->alt); }
// expected-error@+1 {{'a->name' points into what 'a' owns, and 'name2' may release that through argument 1 [weavec-safe:call-alias]}}
void t3(struct obj *a) { name2(a, a->name); }
void t4(struct obj *a) { name2(a, a->alt); }
// expected-error@+1 {{'a->name' points into what 'a' owns, and 'name3' may release that through argument 1 [weavec-safe:call-alias]}}
void t5(struct obj *a) { name3(a, a->name); }
// expected-error@+1 {{'a->b.at' points into what '&a->b' owns, and 'put' may release that through argument 1 [weavec-safe:call-alias]}}
void t6(struct obj *a) { put(&a->b, a->b.at, a->b.cap); }
void t7(struct obj *a) { put2(&a->b, a->b.at, a->b.cap); }
void t8(struct obj *a) {
  if (a->n > 0)
    push(a, &a->v[0]);
}
void t9(struct obj *a) {
  if (a->n > 0)
    push2(a, &a->v[0]);
}
void t10(struct obj *a) { both(a, a->name); }
// expected-error@+1 {{'a->name' points into what 'a' owns, and 'both2' may release that through argument 1 [weavec-safe:call-alias]}}
void t11(struct obj *a) { both2(a, a->name); }
void t12(struct obj *a, struct obj *b) { name(a, b->name); }
