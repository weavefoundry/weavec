// RFC 0043, amendment 219: a borrow follows a block that goes with a struct,
// and what the elements of an array own stays when the array is reallocated.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct box {
  char *WEAVEC_OWNED s;
  int n;
};
struct vec {
  size_t n, cap;
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
};
struct bvec {
  size_t n, cap;
  struct box *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
};
struct buf {
  size_t n;
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p;
};
struct two {
  struct box a, b;
};
struct outer {
  struct box *WEAVEC_OWNED in;
};
void box_set(struct box *b);
void vec_any(struct vec *v);
static void box_free(struct box *b) {
  free(b->s);
  b->s = NULL;
}
int a1(struct box *b) {
  const char *q = b->s;
  struct box c = *b;
  b->s = NULL;
  free(c.s);
// expected-error@+1 {{'q' points into what 'c.s' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return q[0];
}
int a2(struct box *b) {
  const char *q = b->s;
  struct box c = *b;
  b->s = NULL;
  box_set(&c);
// expected-error@+1 {{'q' was taken from 'c' before the call to 'box_set', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
  int k = q[0];
  box_free(&c);
  return k;
}
int a3(struct box *b) {
  const char *q = b->s;
  struct box c = *b;
  b->s = NULL;
  box_set(b);
  int k = q[0];
  box_free(&c);
  return k;
}
int a4(struct box *a, struct box *b) {
  const char *q = a->s;
  struct box t = *a;
  *a = *b;
  *b = t;
  box_free(b);
// expected-error@+1 {{'q' was taken from 'b' before the call to 'box_free', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  return q[0];
}
int a5(struct box *a, struct box *b) {
  const char *q = a->s;
  struct box t = *a;
  *a = *b;
  *b = t;
  box_free(a);
  return q[0];
}
int a5b(void) {
  struct box a = {strdup("x"), 1}, b = {strdup("y"), 1};
  const char *q = a.s;
  struct box t = a;
  a = b;
  b = t;
  box_free(&a);
  int k = q ? q[0] : 0;
  box_free(&b);
  return k;
}
int a6(void) {
  struct box a = {strdup("x"), 1}, b = {strdup("y"), 1};
  const char *q = a.s;
  struct box t = a;
  a = b;
  b = t;
  box_free(&b);
// expected-error@+1 {{'q' was taken from 'b' before the call to 'box_free', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  int k = q ? q[0] : 0;
  box_free(&a);
  return k;
}
const char *a7(struct box *b) {
  const char *q = b->s;
  struct box c = *b;
  b->s = NULL;
  *b = c;
  return q;
}
const char *a8(void) {
  struct box b = {strdup("x"), 1};
  const char *q = b.s;
  struct box c = b;
  box_free(&c);
// expected-error@+1 {{'q' was taken from 'c' before the call to 'box_free', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
  return q;
}
int a9(struct two *t) {
  const char *q = t->a.s;
  struct two u = *t;
  t->a.s = t->b.s = NULL;
  box_free(&u.b);
  int k = q[0];
  box_free(&u.a);
  return k;
}
int a10(struct two *t) {
  const char *q = t->a.s;
  struct two u = *t;
  t->a.s = t->b.s = NULL;
  box_free(&u.a);
// expected-error@+1 {{'q' was taken from 'u.a' before the call to 'box_free', which may release or replace what 'u.a' owns [weavec-safe:stale-borrow]}}
  int k = q[0];
  box_free(&u.b);
  return k;
}
int a11(struct two *t) {
  const char *q = t->a.s;
  struct two u = {t->b, t->a};
  t->a.s = t->b.s = NULL;
  box_free(&u.a);
  int k = q[0];
  box_free(&u.b);
  return k;
}
int a12(struct two *t) {
  const char *q = t->a.s;
  struct two u = {t->b, t->a};
  t->a.s = t->b.s = NULL;
  box_free(&u.b);
// expected-error@+1 {{'q' was taken from 'u.b' before the call to 'box_free', which may release or replace what 'u.b' owns [weavec-safe:stale-borrow]}}
  int k = q[0];
  box_free(&u.a);
  return k;
}
int a13(void) {
  char *WEAVEC_OWNED p = strdup("a");
  const char *q = p;
  struct box b = {p, 1};
  int k = q ? q[0] : 0;
  box_free(&b);
  return k;
}
int a14(void) {
  char *WEAVEC_OWNED p = strdup("a");
  const char *q = p;
  struct box b = {p, 1};
  box_free(&b);
// expected-error@+1 {{'q' was taken from 'b' before the call to 'box_free', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  return q ? q[0] : 0;
}
int a15(int c) {
  char *WEAVEC_OWNED p = strdup("a");
  const char *q = p;
// expected-error@+1 {{'p' is used after it was moved into 'b' [weavec-safe:owner-moved]}}
  struct box b = c ? (struct box){p, 1} : (struct box){p, 2};
  box_free(&b);
// expected-error@+1 {{'q' points into what 'p' owned before it was moved into 'b' [weavec-safe:stale-borrow]}}
  return q ? q[0] : 0;
}
int a16(void) {
  struct box a = {strdup("x"), 1};
  const char *q;
  {
    struct box b = a;
    a.s = NULL;
    q = b.s;
    a = b;
  }
  int k = q ? q[0] : 0;
  free(a.s);
  return k;
}
int a17(struct outer *o) {
  struct box *in = o->in;
  const char *q = in->s;
  struct outer c = *o;
  o->in = NULL;
  if (c.in) {
    box_free(c.in);
    free(c.in);
  }
// expected-error@+1 {{'q' was taken from 'c.in' before the call to 'box_free', which may release or replace what 'c.in' owns [weavec-safe:stale-borrow]}}
  return q[0];
}
int a18(struct outer *o) {
  struct box *in = o->in;
  const char *q = in->s;
  struct outer c = *o;
  o->in = NULL;
  int k = q[0] + in->n;
  if (c.in) {
    box_free(c.in);
    free(c.in);
  }
  return k;
}
int b1(struct vec *v) {
  char **s = &v->at[0];
  char **t = realloc(v->at, 4 * sizeof *t);
  if (!t)
    return 0;
  v->at = t;
  v->cap = 4;
// expected-error@+1 {{'s' points into what 'v->at' owned before it was released by 'realloc' [weavec-safe:stale-borrow]}}
  return *s != NULL;
}
int b2(struct bvec *v) {
  struct box *s = &v->at[0];
  struct box *t = realloc(v->at, 4 * sizeof *t);
  if (!t)
    return 0;
  v->at = t;
  v->cap = 4;
// expected-error@+1 {{'s' points into what 'v->at' owned before it was released by 'realloc' [weavec-safe:stale-borrow]}}
  return s->n;
}
int b3(struct bvec *v) {
  struct box *s = &v->at[0];
  const char *q = s->s;
  struct box *t = realloc(v->at, 4 * sizeof *t);
  if (!t)
    return 0;
  v->at = t;
  v->cap = 4;
  return q[0];
}
int b4(struct bvec *v) {
  const char *q = v->at[0].s;
  struct box *t = realloc(v->at, 4 * sizeof *t);
  if (!t)
    return 0;
  v->at = t;
  v->cap = 4;
  box_free(&v->at[0]);
// expected-error@+1 {{'q' was taken from '*v->at' before the call to 'box_free', which may release or replace what '*v->at' owns [weavec-safe:stale-borrow]}}
  return q[0];
}
int b5(struct vec *v) {
  const char *q = v->at[0];
  char **t = realloc(v->at, 4 * sizeof *t);
  if (!t)
    return 0;
  v->at = t;
  v->cap = 4;
  vec_any(v);
// expected-error@+1 {{'q' was taken from 'v' before the call to 'vec_any', which may release or replace what 'v' owns [weavec-safe:stale-borrow]}}
  return q[0];
}
int b6(struct vec *v) {
  const char *q = v->at[0];
  char **t = realloc(v->at, 4 * sizeof *t);
  if (!t) {
    vec_any(v);
// expected-error@+1 {{'q' was taken from 'v' before the call to 'vec_any', which may release or replace what 'v' owns [weavec-safe:stale-borrow]}}
    return q[0];
  }
  v->at = t;
  v->cap = 4;
  return q[0];
}
int b7(struct vec *v) {
  const char *q = v->at[0];
  char **t = realloc(v->at, 4 * sizeof *t);
  if (!t)
    return q[0];
  free(t[0]);
  t[0] = NULL;
  v->at = t;
  v->cap = 4;
// expected-error@+1 {{'q' points into what 't[...]' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return q[0];
}
int b8(struct buf *b) {
  const char *q = b->p;
  char *t = realloc(b->p, 40);
  if (!t)
    return 0;
  b->p = t;
  b->n = 40;
// expected-error@+1 {{'q' points into what 'b->p' owned before it was released by 'realloc' [weavec-safe:stale-borrow]}}
  return q[0];
}
int b9(struct buf *b) {
  const char *q = b->p;
  char *t = realloc(b->p, 40);
  if (!t)
    return q[0];
  b->p = t;
  b->n = 40;
  return 0;
}
int b10(struct vec *v) {
  const char *q = v->at[0];
  const char *const *r = (const char *const *)v->at;
  char **t = realloc(v->at, 4 * sizeof *t);
  if (!t)
    return 0;
  v->at = t;
  v->cap = 4;
// expected-error@+1 {{'r' points into what 'v->at' owned before it was released by 'realloc' [weavec-safe:stale-borrow]}}
  return q[0] + (r[0] != NULL);
}
int b11(struct vec *v, int k) {
  const char *q = v->at[0];
  for (int i = 0; i < k; i++) {
    char **t = realloc(v->at, (v->cap + 4) * sizeof *t);
    if (!t)
      return q[0];
    v->at = t;
    v->cap += 4;
    for (size_t j = v->cap - 4; j < v->cap; j++)
      v->at[j] = NULL;
  }
  return q[0];
}
int b12(struct vec *v, int k) {
  const char *q = v->at[0];
  for (int i = 0; i < k; i++) {
    char **t = realloc(v->at, (v->cap + 4) * sizeof *t);
    if (!t)
      return 1;
    v->at = t;
    v->cap += 4;
    for (size_t j = v->cap - 4; j < v->cap; j++)
      v->at[j] = NULL;
    free(v->at[i]);
    v->at[i] = NULL;
  }
// expected-error@+1 {{'q' points into what 'v->at[...]' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return q[0];
}
int b13(struct box *WEAVEC_OWNED b) {
  const char *q = b->s;
  struct box *t = realloc(b, 64);
  if (!t) {
    free(b->s);
    free(b);
    return 0;
  }
  int k = q[0];
  free(t->s);
  free(t);
  return k;
}
int b14(struct box *WEAVEC_OWNED b) {
  const char *q = b->s;
  struct box *t = realloc(b, 64);
  if (!t) {
    free(b->s);
    free(b);
    return 0;
  }
  free(t->s);
// expected-error@+1 {{'q' points into what 't->s' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  int k = q[0];
  free(t);
  return k;
}
int b15(struct box *WEAVEC_OWNED b) {
  int *q = &b->n;
  struct box *t = realloc(b, 64);
  if (!t) {
    free(b->s);
    free(b);
    return 0;
  }
// expected-error@+1 {{'q' points into what 'b' owned before it was released by 'realloc' [weavec-safe:stale-borrow]}}
  int k = *q;
  free(t->s);
  free(t);
  return k;
}
int b16(struct vec *v) {
  const char *q = v->at[0];
  char **t = realloc(v->at, 4 * sizeof *t);
  if (!t)
    abort();
  v->at = t;
  v->cap = 4;
  return q[0];
}
static struct box box_make(const char *t) {
  struct box b = {strdup(t), 1};
  return b;
}
struct ent {
  char *WEAVEC_OWNED key;
  struct box val;
  struct ent *WEAVEC_OWNED next;
};
struct map {
  struct ent *WEAVEC_OWNED head;
};
void show(const char *s);
void any(struct bvec *v);
int e1(struct bvec *v) {
  struct box b = box_make("x");
  const char *q = b.s;
  if (v->n == v->cap) {
    box_free(&b);
    return 0;
  }
  v->at[v->n++] = b;
  return q ? q[0] : 0;
}
int e2(struct bvec *v) {
  struct box b = box_make("x");
  const char *q = b.s;
  if (v->n == v->cap) {
    box_free(&b);
    return 0;
  }
  v->at[v->n++] = b;
  box_free(&v->at[0]);
// expected-error@+1 {{'q' was taken from '*v->at' before the call to 'box_free', which may release or replace what '*v->at' owns [weavec-safe:stale-borrow]}}
  return q ? q[0] : 0;
}
int e4(struct bvec *v) {
  if (!v->n)
    return 0;
  const char *q = v->at[v->n - 1].s;
  struct box b = v->at[--v->n];
  v->at[v->n].s = NULL;
  box_free(&b);
// expected-error@+1 {{'q' points into what 'v->at[...]' owned before it was moved into 'b' [weavec-safe:stale-borrow]}}
  return q ? q[0] : 0;
}
int e5(struct ent *e, struct box b) {
  box_free(&e->val);
  const char *q = b.s;
  e->val = b;
  return q ? q[0] : 0;
}
int e6(struct ent *e, struct box b) {
  const char *q = e->val.s;
  box_free(&e->val);
  e->val = b;
// expected-error@+1 {{'q' was taken from 'e->val' before the call to 'box_free', which may release or replace what 'e->val' owns [weavec-safe:stale-borrow]}}
  return q ? q[0] : 0;
}
const char *e7(struct map *m, const char *k, struct box b) {
  struct ent *e = calloc(1, sizeof *e);
  if (!e) {
    box_free(&b);
    return NULL;
  }
  e->key = strdup(k);
  const char *q = b.s;
  e->val = b;
  e->next = m->head;
  m->head = e;
  return q;
}
const char *e8(struct map *m, const char *k, struct box b) {
  struct ent *e = calloc(1, sizeof *e);
  if (!e) {
    box_free(&b);
    return NULL;
  }
  e->key = strdup(k);
  e->val = b;
  e->next = m->head;
  m->head = e;
  return e->val.s;
}
struct box e9(const char *t) {
  struct box b = box_make(t);
  const char *q = b.s;
  if (q)
    show(q);
  struct box c = b;
  if (q)
    show(q);
  return c;
}
static struct box take(struct box *b) {
  struct box t = *b;
  b->s = NULL;
  b->n = 0;
  return t;
}
int e10(struct box *b) {
  struct box c = take(b);
  const char *q = c.s;
  *b = c;
  return q ? q[0] : 0;
}
int e12(struct box *b) {
  const char *q = b->s;
  struct box c = take(b);
  box_free(&c);
// expected-error@+1 {{'q' was taken from 'b' before the call to 'take', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  return q ? q[0] : 0;
}
static void swap(struct box *a, struct box *b) {
  struct box t = *a;
  *a = *b;
  *b = t;
}
int e13(void) {
  struct box a = box_make("a"), b = box_make("b");
  const char *q = a.s;
  swap(&a, &b);
  int k = q ? q[0] : 0;
  box_free(&a);
  box_free(&b);
  return k;
}
int e14(void) {
  struct box a = box_make("a"), b = box_make("b");
  const char *q = a.s;
  swap(&a, &b);
  box_free(&b);
// expected-error@+1 {{'q' was taken from 'b' before the call to 'box_free', which may release or replace what 'b' owns [weavec-safe:stale-borrow]}}
  int k = q ? q[0] : 0;
  box_free(&a);
  return k;
}
void e15(struct bvec *v) {
  for (size_t i = 0; i + 1 < v->n; i++)
    for (size_t j = i + 1; j < v->n; j++)
      if (v->at[j].n < v->at[i].n) {
        struct box t = v->at[i];
        v->at[i] = v->at[j];
        v->at[j] = t;
      }
}
void e16(struct bvec *v) {
  for (size_t i = 0, j = v->n; i + 1 < j; i++) {
    j--;
    struct box t = v->at[i];
    v->at[i] = v->at[j];
    v->at[j] = t;
  }
}
int e17(struct bvec *v, size_t i) {
  if (i >= v->n)
    return 0;
  struct box b = v->at[i];
  for (size_t j = i; j + 1 < v->n; j++)
    v->at[j] = v->at[j + 1];
  v->n--;
  v->at[v->n].s = NULL;
  box_free(&b);
  return 1;
}
int e18(struct bvec *v, size_t i) {
  if (i >= v->n)
    return 0;
  box_free(&v->at[i]);
  v->at[i] = v->at[--v->n];
  v->at[v->n].s = NULL;
  return 1;
}
int e19(struct bvec *v, struct box b) {
  if (v->n == v->cap) {
    size_t c = v->cap ? v->cap * 2 : 8;
    struct box *t = realloc(v->at, c * sizeof *t);
    if (!t) {
      box_free(&b);
      return -1;
    }
    for (size_t i = v->cap; i < c; i++)
      t[i] = (struct box){0};
    v->at = t;
    v->cap = c;
  }
  v->at[v->n++] = b;
  return 0;
}
int f1(struct bvec *v) {
  struct box b = box_make("x");
  const char *q = b.s;
  if (v->n == v->cap) {
    box_free(&b);
    return 0;
  }
  v->at[v->n++] = b;
  any(v);
// expected-error@+1 {{'q' was taken from 'v' before the call to 'any', which may release or replace what 'v' owns [weavec-safe:stale-borrow]}}
  return q ? q[0] : 0;
}
int f2(struct bvec *v) {
  struct box b = box_make("x");
  const char *q = b.s;
  if (v->n == v->cap) {
    box_free(&b);
    return 0;
  }
  v->at[v->n++] = b;
  box_free(&v->at[--v->n]);
// expected-error@+1 {{'q' was taken from '*v->at' before the call to 'box_free', which may release or replace what '*v->at' owns [weavec-safe:stale-borrow]}}
  return q ? q[0] : 0;
}
int f3(struct bvec *v) {
  struct box b = box_make("x");
  const char *q = b.s;
  if (v->n == v->cap) {
    box_free(&b);
    return 0;
  }
  v->at[v->n++] = b;
  struct box *t = realloc(v->at, 2 * v->n * sizeof *t);
  if (!t)
    return 0;
  v->at = t;
  v->cap = 2 * v->n;
  return q ? q[0] : 0;
}
int f4(struct bvec *WEAVEC_OWNED v) {
  struct box b = box_make("x");
  const char *q = b.s;
  if (v->n == v->cap) {
    box_free(&b);
// expected-error@+1 {{returning while 'v' may still own its block [weavec-safe:owner-leak]}}
    return 0;
  }
  v->at[v->n++] = b;
  for (size_t i = 0; i < v->n; i++)
    box_free(&v->at[i]);
  free(v->at);
  free(v);
// expected-error@+1 {{'q' points into what 'v->at' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return q ? q[0] : 0;
}
int f5(struct box *at, size_t n, struct box b) {
  const char *q = b.s;
  if (!n) {
    box_free(&b);
    return 0;
  }
  box_free(&at[0]);
  at[0] = b;
  return q ? q[0] : 0;
}
int f6(struct box *at, size_t n, struct box b) {
  const char *q = b.s;
  if (!n) {
    box_free(&b);
    return 0;
  }
  box_free(&at[0]);
  at[0] = b;
  box_free(&at[0]);
// expected-error@+1 {{'q' was taken from 'at' before the call to 'box_free', which may release or replace what 'at' owns [weavec-safe:stale-borrow]}}
  return q ? q[0] : 0;
}
int f7(struct box b) {
  struct box at[2] = {0};
  const char *q = b.s;
  at[0] = b;
  box_free(&at[0]);
// expected-error@+1 {{'q' was taken from 'at' before the call to 'box_free', which may release or replace what 'at' owns [weavec-safe:stale-borrow]}}
  return q ? q[0] : 0;
}
int f8(struct box b, int i) {
  struct box at[2] = {0};
  const char *q = b.s;
  at[i & 1] = b;
  box_free(&at[0]);
  box_free(&at[1]);
// expected-error@+1 {{'q' was taken from 'at' before the call to 'box_free', which may release or replace what 'at' owns [weavec-safe:stale-borrow]}}
  return q ? q[0] : 0;
}
int f9(struct box b, int i) {
  struct box at[2] = {0};
  const char *q = b.s;
  at[i & 1] = b;
  int k = q ? q[0] : 0;
  box_free(&at[0]);
  box_free(&at[1]);
  return k;
}
const char *f10(struct box b, int i) {
  struct box at[2] = {0};
  const char *q = b.s;
  at[i & 1] = b;
  box_free(&at[0]);
  box_free(&at[1]);
// expected-error@+1 {{'q' was taken from 'at' before the call to 'box_free', which may release or replace what 'at' owns [weavec-safe:stale-borrow]}}
  return q;
}
int g6(struct box *at, size_t n) {
  if (!n)
    return 0;
  const char *q = at[0].s;
  box_free(&at[0]);
// expected-error@+1 {{'q' was taken from 'at' before the call to 'box_free', which may release or replace what 'at' owns [weavec-safe:stale-borrow]}}
  return q ? q[0] : 0;
}
int g7(struct box b) {
  struct box at[2] = {0};
  at[0] = b;
  const char *q = at[0].s;
  box_free(&at[0]);
// expected-error@+1 {{'q' was taken from 'at' before the call to 'box_free', which may release or replace what 'at' owns [weavec-safe:stale-borrow]}}
  return q ? q[0] : 0;
}
int g8(struct box b, int i) {
  struct box at[2] = {0};
  at[i & 1] = b;
  const char *q = at[i & 1].s;
  box_free(&at[0]);
  box_free(&at[1]);
// expected-error@+1 {{'q' was taken from 'at' before the call to 'box_free', which may release or replace what 'at' owns [weavec-safe:stale-borrow]}}
  return q ? q[0] : 0;
}
