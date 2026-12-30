// RFC 0043 amendment 235: what a call changes through a second pointer to the
// same object ends the borrows that were read through the first.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n, cap;
};
struct box {
  struct vec *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) v;
  int n;
};
#include <stdio.h>
static void clear(struct vec *v) {
  free(v->at);
  v->at = NULL;
  v->cap = v->n = 0;
}
struct pool {
  struct vec *vecs;
  int n;
};
struct vec *pick(struct pool *p, int i);
int f1(struct pool *p) {
  struct vec *v = pick(p, 1);
  const int *q = v->at;
  free(v->at);
  v->at = NULL;
// expected-error@+1 {{'q' points into what 'v->at' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return q ? *q : 0;
}
int f2(struct pool *p) {
  struct vec *v = p->vecs;
  const int *q = v->at;
  free(v->at);
  v->at = NULL;
// expected-error@+1 {{'q' points into what 'v->at' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return q ? *q : 0;
}
int f3(struct pool *p) {
  struct vec *v = p->vecs;
  const int *q = v->at;
  clear(v);
// expected-error@+1 {{'q' may point into what 'v' owned before the call to 'clear', which may release or replace it [weavec-safe:stale-borrow]}}
  return q ? *q : 0;
}
int f4(struct pool *p) {
  struct vec *v = &p->vecs[2];
  const int *q = v->at;
  clear(v);
// expected-error@+1 {{'q' may point into what 'v' owned before the call to 'clear', which may release or replace it [weavec-safe:stale-borrow]}}
  return q ? *q : 0;
}
int f5(struct pool *p) {
  struct vec *v = p->vecs + 2;
  const int *q = v->at;
  clear(v);
// expected-error@+1 {{'q' may point into what 'v' owned before the call to 'clear', which may release or replace it [weavec-safe:stale-borrow]}}
  return q ? *q : 0;
}
int f6(struct pool *p) {
  for (struct vec *v = p->vecs, *e = v + p->n; v < e; v++) {
    const int *q = v->at;
    clear(v);
    if (q)
// expected-error@+1 {{'q' may point into what 'v' owned before the call to 'clear', which may release or replace it [weavec-safe:stale-borrow]}}
      return *q;
  }
  return 0;
}
struct own {
  struct vec *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) vecs;
  int n;
};
int g1(struct own *p) {
  struct vec *v = &p->vecs[2];
  const int *q = v->at;
  clear(v);
// expected-error@+1 {{'q' was taken from 'v' before the call to 'clear', which may release or replace what 'v' owns [weavec-safe:stale-borrow]}}
  return q ? *q : 0;
}
int g2(struct own *p) {
  struct vec *v = p->vecs;
  const int *q = v->at;
  clear(v);
// expected-error@+1 {{'q' was taken from '*p->vecs' before the call to 'clear', which may release or replace what '*p->vecs' owns [weavec-safe:stale-borrow]}}
  return q ? *q : 0;
}
int g3(struct vec *v) {
  const int *q = v->at;
  clear(v);
// expected-error@+1 {{'q' was taken from 'v' before the call to 'clear', which may release or replace what 'v' owns [weavec-safe:stale-borrow]}}
  return q ? *q : 0;
}
struct two {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  char *WEAVEC_OWNED name;
  int cap;
};
struct tops {
  struct two *cur;
  int n;
};
static void unname(struct two *t) {
  free(t->name);
  t->name = NULL;
}
extern void other(struct two *t);
extern void looks(const struct two *t);
int h1(struct tops *p) {
  struct two *v = p->cur;
  const int *q = v->at;
  int n = v->cap;
  unname(v);
  return q && n ? *q : 0;
}
int h2(struct tops *p) {
  struct two *v = p->cur;
  const int *q = v->at;
  int n = v->cap;
  other(v);
// expected-error@+1 {{'q' may point into what 'v' owned before the call to 'other', which may release or replace it [weavec-safe:stale-borrow]}}
  return q && n ? *q : 0;
}
int h3(struct tops *p) {
  struct two *v = p->cur;
  const int *q = v->at;
  int n = v->cap;
  looks(v);
  return q && n ? *q : 0;
}
int h4(struct pool *p, int i) {
  struct vec *v = p->vecs;
  const int *q = v->at;
  v = p->vecs + i;
  clear(v);
  return q ? *q : 0;
}
int h5(struct pool *p, int i) {
  struct vec *v = p->vecs, *w = p->vecs + i;
  const int *q = v->at;
  clear(w);
  return q ? *q : 0;
}
int h6(struct pool *p, int i) {
  struct vec *v = p->vecs;
  const struct vec *w = v;
  clear(v);
  return w->n;
}
int h7(struct pool *p) {
  struct vec *v = p->vecs;
  clear(v);
  const int *q = v->at;
  return q ? *q : 0;
}
struct lst {
  struct lst *WEAVEC_OWNED next;
  struct lst *up;
  int v;
};
static void cut(struct lst *l) {
  while (l->next) {
    struct lst *n = l->next;
    l->next = n->next;
    free(n);
  }
}
int h8(struct lst *l) {
  struct lst *u = l->up;
  if (!u)
    return 0;
  struct lst *n = u->next;
  cut(u);
// expected-error@+1 {{'n' may point into what 'u' owned before the call to 'cut', which may release or replace it [weavec-safe:stale-borrow]}}
  return n ? n->v : 0;
}
int h9(struct lst *l) {
  struct lst *u = l->up;
  if (!u)
    return 0;
  cut(u);
  return u->v + (u->next ? u->next->v : 0);
}
int i1(struct pool *p, int i) {
  struct vec *v = p->vecs;
  const int *q = v->at;
  for (int k = 0; k < i; k++) {
    clear(v);
    v++;
  }
// expected-error@+1 {{'q' may point into what 'v' owned before the call to 'clear', which may release or replace it [weavec-safe:stale-borrow]}}
  return q ? *q : 0;
}
int i2(struct pool *p) {
  struct vec *v = p->vecs;
  const int *q = v->at;
  int n = v->cap;
  int s = q && n ? *q : 0;
  clear(v);
  q = v->at;
  return q ? s : 0;
}
int i3(struct pool *p, int c) {
  struct vec *v = p->vecs;
  const int *q = v->at;
  if (c) {
    clear(v);
    q = NULL;
  }
  return q ? *q : 0;
}
int i4(struct pool *p, int c) {
  struct vec *v = p->vecs;
  const int *q = v->at;
  if (c)
    clear(v);
// expected-error@+1 {{'q' may point into what 'v' owned before the call to 'clear', which may release or replace it [weavec-safe:stale-borrow]}}
  return q ? *q : 0;
}
int i5(struct pool *p, int c) {
  struct vec *v = c ? p->vecs : p->vecs + 1;
  const int *q = v->at;
  clear(v);
// expected-error@+1 {{'q' may point into what 'v' owned before the call to 'clear', which may release or replace it [weavec-safe:stale-borrow]}}
  return q ? *q : 0;
}
