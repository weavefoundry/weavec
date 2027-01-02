// RFC 0043 amendment 233: 'add(&a, &a, &b)', where a function of the file
// takes one object as what it changes and as what it only reads: its body is
// read as if both were one.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct {
  uint32_t *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) d;
  size_t n, cap;
} big;
static void grow(big *b, size_t cap) {
  if (cap <= b->cap)
    return;
  uint32_t *d = realloc(b->d, cap * sizeof *d);
  if (!d)
    abort();
  b->d = d;
  b->cap = cap;
}
static void add(big *r, const big *a, const big *b) {
  size_t n = a->n > b->n ? a->n : b->n;
  grow(r, n + 1);
  uint64_t c = 0;
  for (size_t i = 0; i < n; i++) {
    c += (uint64_t)(i < a->n ? a->d[i] : 0) + (i < b->n ? b->d[i] : 0);
    r->d[i] = (uint32_t)c;
    c >>= 32;
  }
  r->d[n] = (uint32_t)c;
  r->n = n + 1;
}
static void copy(big *to, const big *from) {
  if (to == from)
    return;
  free(to->d);
  to->d = NULL;
  to->cap = to->n = 0;
  grow(to, from->n + 1);
  memcpy(to->d, from->d, from->n * 4);
  to->n = from->n;
}
static void copy2(big *to, const big *from) {
  free(to->d);
  to->d = NULL;
  to->cap = to->n = 0;
  grow(to, from->n + 1);
  memcpy(to->d, from->d, from->n * 4);
  to->n = from->n;
}
static void copy3(big *to, const big *from) {
  if (to != from) {
    free(to->d);
    to->d = NULL;
    to->cap = to->n = 0;
  }
  grow(to, from->n + 1);
  if (to != from)
    memcpy(to->d, from->d, from->n * 4);
  to->n = from->n;
}
static void held(big *r, const big *a) {
  const uint32_t *p = a->d;
  grow(r, a->n * 2);
  for (size_t i = 0; i < a->n; i++)
    r->d[i] = p[i];
}
static void deep(big *r, const big *a) { add(r, a, a); }
static void deep2(big *r, const big *a) { held(r, a); }
static uint32_t rec(big *r, const big *a, int k) {
  if (k > 0)
    return rec(r, a, k - 1);
  grow(r, 4);
  return a->n ? a->d[0] : 0;
}
static void step(big *r, const big *a) {
  a++;
  grow(r, a->n);
}
static const uint32_t *first(big *r, const big *a WEAVEC_LIFETIMEBOUND) {
  grow(r, a->n + 2);
  return a->d;
}
static void mul(big *r, const big *a, const big *b) {
  big t = {0};
  grow(&t, a->n + b->n + 1);
  t.d[0] = a->n && b->n ? a->d[0] * b->d[0] : 0;
  t.n = 1;
  free(r->d);
  *r = t;
}
static void mulbad(big *r, const big *a, const big *b) {
  free(r->d);
  r->d = NULL;
  r->n = r->cap = 0;
  grow(r, a->n + b->n + 1);
  r->d[0] = a->d[0] * b->d[0];
  r->n = 1;
}
void other(big *r, const big *a);
void t1(big *x, big *y) {
  add(x, x, y);
  add(x, y, x);
  add(x, x, x);
  add(x, y, y);
}
void t2(big *x, big *y) {
  copy(x, x);
  copy3(x, x);
}
void t3(big *x, big *y) { copy2(x, x); }
// expected-error@+1 {{'x' and 'x' overlap, and 'held' may change owners through argument 1 [weavec-safe:call-alias]}}
void t4(big *x, big *y) { held(x, x); }
void t5(big *x, big *y) { deep(x, x); }
// expected-error@+1 {{'x' and 'x' overlap, and 'deep2' may change owners through argument 1 [weavec-safe:call-alias]}}
void t6(big *x, big *y) { deep2(x, x); }
void t7(big *x, big *y) { rec(x, x, 3); }
// expected-error@+1 {{'x' and 'x' overlap, and 'step' may change owners through argument 1 [weavec-safe:call-alias]}}
void t8(big *x, big *y) { step(x, x); }
// expected-error@+1 {{'x' and 'x' overlap, and 'other' may change owners through argument 1 [weavec-safe:call-alias]}}
void t9(big *x, big *y) { other(x, x); }
void u1(void) {
  big a = {0}, b = {0};
  add(&a, &a, &b);
  mul(&a, &a, &a);
  mul(&a, &a, &b);
  free(a.d);
  free(b.d);
}
void u2(void) {
  big a[2] = {{0}};
  add(&a[0], &a[0], &a[1]);
  free(a[0].d);
  free(a[1].d);
}
void u3(big *x, int i, int j) { add(&x[i], &x[i], &x[j]); }
uint32_t u4(big *x) {
  const uint32_t *p = first(x, x);
  return p ? *p : 0;
}
uint32_t u5(big *x) {
  const uint32_t *p = first(x, x);
  grow(x, 99);
// expected-error@+1 {{'p' was taken from 'x' before the call to 'grow', which may release or replace what 'x' owns [weavec-safe:stale-borrow]}}
  return p ? *p : 0;
}
void u6(big *x, big *y) { mulbad(x, x, y); }
void u7(big *x) {
  const big *y = x;
  add(x, y, x);
}
struct pair {
  big a, b;
};
void u8(struct pair *p) {
  add(&p->a, &p->a, &p->b);
  mul(&p->b, &p->a, &p->b);
}
typedef struct node {
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
  int v;
} node;
static void set(node *to, const node *from) {
  char *s = NULL;
  if (from->name) {
    size_t n = strlen(from->name);
    s = malloc(n + 1);
    if (!s)
      abort();
    memcpy(s, from->name, n + 1);
  }
  free(to->name);
  to->name = s;
  to->v = from->v;
}
static void cutset(node *to, const node *from) {
  while (to->next) {
    node *n = to->next;
    to->next = n->next;
    free(n->name);
    free(n);
  }
  to->v = from->v;
}
void n1(node *a) { set(a, a); }
void n2(node *a) { cutset(a, a); }
void n3(node *a) {
  if (a->next)
// expected-error@+1 {{'a->next' and 'a' overlap, and 'cutset' may change owners through argument 1 [weavec-safe:call-alias]}}
    cutset(a, a->next);
}
void n4(node *a) {
  if (a->next)
    set(a, a->next);
}
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n, cap;
};
static void push(struct vec *v, int x) {
  if (v->n == v->cap) {
    int cap = v->cap ? v->cap * 2 : 4;
    int *p = realloc(v->at, (size_t)cap * sizeof *p);
    if (!p)
      abort();
    v->at = p;
    v->cap = cap;
  }
  v->at[v->n++] = x;
}
static void extend(struct vec *v, const struct vec *o) {
  int n = o->n;
  for (int i = 0; i < n; i++)
    push(v, o->at[i]);
}
static void extend2(struct vec *v, const struct vec *o) {
  for (const int *p = o->at, *e = p + o->n; p < e; p++)
    push(v, *p);
}
void v1(struct vec *a) { extend(a, a); }
// expected-error@+1 {{'a' and 'a' overlap, and 'extend2' may change owners through argument 1 [weavec-safe:call-alias]}}
void v2(struct vec *a) { extend2(a, a); }
// expected-error@+1 {{'a + i' and 'a + 1' overlap, and 'extend2' may change owners through argument 1 [weavec-safe:call-alias]}}
void v3(struct vec *a, int i) { extend2(a + 1, a + i); }
void v4(struct vec *a, int i) {
  extend(a + 1, a + i);
  extend(&a[i], &a[0]);
}
