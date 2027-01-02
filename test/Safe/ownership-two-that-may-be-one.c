// RFC 0043 amendment 235: what stays accepted: a release through another
// pointer that only may lead to the same object is held when the program runs
// (RFC 0062).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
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
struct two {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  char *WEAVEC_OWNED name;
  int cap;
};
struct tops {
  struct two *cur;
  int n;
};
int h1(struct tops *p) {
  struct two *v = p->cur;
  const int *q = v->at;
  int n = v->cap;
  free(v->name);
  v->name = NULL;
  return q && n ? *q : 0;
}
int h4(struct pool *p, int i) {
  struct vec *v = p->vecs;
  const int *q = v->at;
  v = p->vecs + i;
  free(v->at);
  v->at = NULL;
  v->cap = 0;
  return q ? *q : 0;
}
int h5(struct pool *p, int i) {
  struct vec *v = p->vecs, *w = p->vecs + i;
  const int *q = v->at;
  free(w->at);
  w->at = NULL;
  w->cap = 0;
  return q ? *q : 0;
}
