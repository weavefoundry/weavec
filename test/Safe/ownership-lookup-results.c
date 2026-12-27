// RFC 0043 amendment 191: borrows that functions of the file return of what a
// pointer to `const` leads to: an element, a text or a node, found by a loop, a
// recursion or a choice. They end when a call or a release ends what they
// point to, and only then.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct str {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED s;
};
struct item {
  struct str name;
  int v;
};
struct vec {
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(len) items;
  size_t len;
};
static const struct item *at(const struct vec *v, size_t i) {
  return i < v->len ? &v->items[i] : NULL;
}
static const char *WEAVEC_NULL_TERMINATED label(const struct vec *v, size_t i) {
  return i < v->len ? v->items[i].name.s : "";
}
static const struct item *best(const struct vec *v) {
  const struct item *b = NULL;
  for (size_t i = 0; i < v->len; i++)
    if (!b || v->items[i].v > b->v)
      b = &v->items[i];
  return b;
}
static const struct item *best2(const struct vec *v) {
  const struct item *b = v->items;
  for (size_t i = 1; i < v->len; i++) {
    const struct item *c = &v->items[i];
    if (c->v > b->v)
      b = c;
  }
  return b;
}
static int push(struct vec *v, int x) {
  struct item *n = realloc(v->items, (v->len + 1) * sizeof *n);
  if (!n)
    return -1;
  n[v->len] = (struct item){{NULL}, x};
  v->items = n;
  v->len++;
  return 0;
}
static void relabel(struct vec *v, size_t i) {
  if (i < v->len) {
    free(v->items[i].name.s);
    v->items[i].name.s = strdup("x");
  }
}
static void sorted(struct vec *v) {
  if (v->len > 1)
    v->items[0].v = 1;
}
int stale1(struct vec *v) {
  const struct item *i = at(v, 0);
  if (push(v, 1))
    return 0;
  return i ? i->v : 0; // expected-error {{'i' was taken from 'v' before the call to 'push', which may release or replace what 'v' owns [weavec-safe:stale-borrow]}}
}
int stale2(struct vec *v) {
  const char *s = label(v, 0);
  relabel(v, 0);
  return s[0]; // expected-error {{'s' was taken from 'v' before the call to 'relabel', which may release or replace what 'v' owns [weavec-safe:stale-borrow]}}
}
int stale3(struct vec *v) {
  const struct item *i = best(v);
  if (push(v, 1))
    return 0;
  return i ? i->v : 0; // expected-error {{'i' was taken from 'v' before the call to 'push', which may release or replace what 'v' owns [weavec-safe:stale-borrow]}}
}
int stale4(struct vec *v) {
  if (!v->len)
    return 0;
  const struct item *i = best2(v);
  if (push(v, 1))
    return 0;
  return i ? i->v : 0; // expected-error {{'i' was taken from 'v' before the call to 'push', which may release or replace what 'v' owns [weavec-safe:stale-borrow]}}
}
int fine1(struct vec *v) {
  const struct item *i = at(v, 0);
  relabel(v, 0);
  return i ? i->v : 0;
}
int fine2(struct vec *v) {
  const struct item *i = best(v);
  sorted(v);
  return i ? i->v : 0;
}
int fine3(struct vec *v) {
  const char *s = label(v, 0);
  sorted(v);
  return s[0];
}
static const char *WEAVEC_NULL_TERMINATED
skip(const char *WEAVEC_NULL_TERMINATED s) {
  while (*s == ' ')
    s++;
  return s;
}
int stale5(void) {
  char *p = strdup("  a");
  if (!p)
    return 0;
  const char *q = skip(p);
  free(p);
  return q[0]; // expected-error {{'q' points into what 'p' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int fine4(void) {
  char *p = strdup("  a");
  if (!p)
    return 0;
  const char *q = skip(p);
  int c = q[0];
  free(p);
  return c;
}
struct tree {
  struct tree *WEAVEC_OWNED l, *WEAVEC_OWNED r;
  int k;
};
static const struct tree *tfind(const struct tree *t, int k) {
  if (!t || t->k == k)
    return t;
  return tfind(k < t->k ? t->l : t->r, k);
}
static const struct tree *tmin(const struct tree *t) {
  while (t && t->l)
    t = t->l;
  return t;
}
static void tfree(struct tree *WEAVEC_OWNED t) {
  if (!t)
    return;
  tfree(t->l);
  t->l = NULL;
  tfree(t->r);
  t->r = NULL;
  free(t);
}
int stale6(struct tree *t) {
  const struct tree *m = tmin(t);
  tfree(t->l);
  t->l = NULL;
  return m ? m->k : 0; // expected-error {{'m' points into what 't->l' owned before it was moved to 'tfree' [weavec-safe:stale-borrow]}}
}
int stale7(struct tree *t) {
  const struct tree *m = tfind(t, 3);
  tfree(t->l);
  t->l = NULL;
  return m ? m->k : 0; // expected-error {{'m' points into what 't->l' owned before it was moved to 'tfree' [weavec-safe:stale-borrow]}}
}
int fine5(struct tree *t) {
  const struct tree *m = tmin(t);
  int k = m ? m->k : 0;
  tfree(t->l);
  t->l = NULL;
  return k;
}
struct cfg {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
  const struct cfg *parent;
};
static const char *WEAVEC_NULL_TERMINATED cname(const struct cfg *c) {
  return c->name ? c->name : c->parent ? "p" : "d";
}
int stale8(struct cfg *c) {
  const char *n = cname(c);
  free(c->name);
  c->name = NULL;
  return n[0]; // expected-error {{'n' points into what 'c->name' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int fine6(struct cfg *c) {
  const char *n = cname(c);
  c->parent = NULL;
  return n[0];
}
