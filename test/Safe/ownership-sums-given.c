// RFC 0043 amendment 236: a call that is given an owner's place as a sum, or
// as one of two values.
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
static void extend2(struct vec *v, const struct vec *o) {
  const int *p = o->at;
  free(v->at);
  v->at = NULL;
  v->cap = v->n = 0;
  if (p && o->cap > 0)
    v->n = p[0];
}
// expected-error@+1 {{'a + i' and 'a + 1' overlap, and 'extend2' may change owners through argument 1 [weavec-safe:call-alias]}}
void c1(struct vec *a, int i) { extend2(a + 1, a + i); }
// expected-error@+1 {{'a + 1' and 'a + i' overlap, and 'extend2' may change owners through argument 1 [weavec-safe:call-alias]}}
void c2(struct vec *a, int i) { extend2(a + i, a + 1); }
// expected-error@+1 {{'&a[i]' and 'a + 1' overlap, and 'extend2' may change owners through argument 1 [weavec-safe:call-alias]}}
void c3(struct vec *a, int i) { extend2(a + 1, &a[i]); }
// expected-error@+1 {{'&a[i]' and '&a[1]' overlap, and 'extend2' may change owners through argument 1 [weavec-safe:call-alias]}}
void c4(struct vec *a, int i) { extend2(&a[1], &a[i]); }
// expected-error@+1 {{'&a[i]' and '&a[i]' overlap, and 'extend2' may change owners through argument 1 [weavec-safe:call-alias]}}
void c5(struct vec *a, int i) { extend2(&a[i], &a[i]); }
void c6(struct vec *a, int i) {
  struct vec *b = a + 1;
// expected-error@+1 {{'a + i' and 'b' overlap, and 'extend2' may change owners through argument 1 [weavec-safe:call-alias]}}
  extend2(b, a + i);
}
void c7(struct vec *a, int i) {
  struct vec *b = a + 1, *c = a + i;
// expected-error@+1 {{'c' and 'b' overlap, and 'extend2' may change owners through argument 1 [weavec-safe:call-alias]}}
  extend2(b, c);
}
void c8(struct vec *a, struct vec *b, int i) {
// expected-error@+1 {{'i > 3 ? a : b' and 'i ? a : b' overlap, and 'extend2' may change owners through argument 1 [weavec-safe:call-alias]}}
  extend2(i ? a : b, i > 3 ? a : b);
}
// expected-error@+1 {{'a + i' and 'a + i' overlap, and 'extend2' may change owners through argument 1 [weavec-safe:call-alias]}}
void c9(struct vec *a, int i) { extend2(a + i, a + i); }
struct pool {
  struct vec *vecs;
};
// expected-error@+1 {{'p->vecs' and 'p->vecs' overlap, and 'extend2' may change owners through argument 1 [weavec-safe:call-alias]}}
void d1(struct pool *p) { extend2(p->vecs, p->vecs); }
void d2(struct pool *p, int i) { extend2(p->vecs + i, &p->vecs[i]); }
struct vec *pick(struct pool *p, int i) { return p->vecs + i; }
void d3(struct pool *p) { extend2(pick(p, 1), pick(p, 2)); }
int d4(struct pool *p) {
  const int *q = pick(p, 1)->at;
  extend2(pick(p, 1), pick(p, 2));
  return q ? *q : 0;
}
extern struct vec all[4];
struct vec all[4];
// expected-error@+1 {{'&all[i]' and '&all[1]' overlap, and 'extend2' may change owners through argument 1 [weavec-safe:call-alias]}}
void d5(int i) { extend2(&all[1], &all[i]); }
// expected-error@+1 {{'all + i' and 'all + 1' overlap, and 'extend2' may change owners through argument 1 [weavec-safe:call-alias]}}
void d6(int i) { extend2(all + 1, all + i); }
