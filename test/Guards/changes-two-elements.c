// RFC 0062 amendment 8: two pointers that may be one element or one node, in
// one function: what was read through one is held while the other's block is
// released, whatever is done with the block's memory next.
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe -fweavec-safe-checks=bounds %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n, cap;
};
struct pool {
  struct vec *vecs;
  int n;
};
static int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) make(int n, int v) {
  int *p = malloc((size_t)n * sizeof *p);
  if (!p)
    abort();
  for (int i = 0; i < n; i++)
    p[i] = v;
  return p;
}
__attribute__((noinline)) int h5(struct pool *p, int i) {
  struct vec *v = p->vecs, *w = p->vecs + i;
  const int *q = v->at;
  int n = v->cap;
  free(w->at);
  w->at = make(10, 99);
  w->cap = 10;
  return q && n ? *q : 0;
}
__attribute__((noinline)) int h6(struct pool *p, int i) {
  struct vec *v = p->vecs, *w = p->vecs + i;
  const int *q = v->at;
  int n = v->cap;
  free(w->at);
  w->at = NULL;
  w->cap = 0;
  int *t = make(10, 99);
  int r = q && n ? *q : 0;
  free(t);
  return r;
}
struct node {
  struct node *WEAVEC_OWNED next;
  int v;
};
struct ref {
  struct node *a, *b;
};
__attribute__((noinline)) int h7(struct ref *p) {
  struct node *v = p->a, *w = p->b;
  const struct node *q = v->next;
  free(w->next);
  w->next = NULL;
  struct node *t = malloc(sizeof *t);
  if (!t)
    abort();
  t->next = NULL;
  t->v = 55;
  int r = q ? q->v : -1;
  free(t);
  return r;
}
int main(void) {
  struct vec v[2] = {{make(10, 1), 10, 10}, {make(10, 2), 10, 10}};
  struct pool p = {v, 2};
  printf("%d\n", h5(&p, 0));
  printf("%d\n", h6(&p, 0));
  free(v[0].at);
  v[0].at = NULL;
  v[0].cap = 0;
  free(v[1].at);
  v[1].at = NULL;
  v[1].cap = 0;
  struct node m = {0};
  m.next = malloc(sizeof *m.next);
  if (!m.next)
    abort();
  m.next->next = NULL;
  m.next->v = 7;
  struct ref r = {&m, &m};
  printf("%d\n", h7(&r));
  free(m.next);
}
// CHECK: 0
// CHECK-NEXT: 0
// CHECK-NEXT: 0
