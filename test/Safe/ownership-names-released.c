// RFC 0043 amendment 238: an array of owners is not released while its
// elements may own blocks.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct vs {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) a;
  int n;
};
struct h {
  struct vs *WEAVEC_OWNED v;
};
void a1(struct h *p, struct vs *WEAVEC_OWNED v) {
  for (int i = 0; i < v->n; i++)
// expected-error@+1 {{'v->a[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(v->a[i]);
// expected-error@+1 {{'the value' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
  free(p->v ? NULL : NULL);
  struct h k = {v};
// expected-error@+1 {{the elements of 'k.v->a' may still own blocks when 'k.v->a' is released: 'k.v->a[i]' [weavec-safe:owner-leak]}}
  free(k.v->a);
  free(k.v);
}
void a2(struct vs *WEAVEC_OWNED v) {
  for (int i = 0; i < v->n; i++) {
    free(v->a[i]);
    v->a[i] = NULL;
  }
  struct vs *w = v;
  free(w->a);
  free(w);
}
void a3(struct h *p) {
  struct vs *v = p->v;
  if (!v)
    return;
  for (int i = 0; i < v->n; i++) {
    free(v->a[i]);
    v->a[i] = NULL;
  }
  p->v = NULL;
  free(v->a);
  free(v);
}
void a4(struct h *p) {
  struct vs *v = p->v;
  if (!v)
    return;
  p->v = NULL;
// expected-error@+1 {{the elements of 'v->a' may still own blocks when 'v->a' is released: 'v->a[i]' [weavec-safe:owner-leak]}}
  free(v->a);
  free(v);
}
void a5(struct vs *WEAVEC_OWNED v) {
// expected-error@+1 {{the elements of 'v->a' may still own blocks when 'v->a' is released: 'v->a[i]' [weavec-safe:owner-leak]}}
  free(v->a);
  free(v);
}
void a6(struct h *p) {
  struct vs *v = p->v;
  if (!v)
    return;
// expected-error@+1 {{the elements of 'p->v->a' may still own blocks when 'p->v->a' is released: 'p->v->a[i]' [weavec-safe:owner-leak]}}
  free(v->a);
  free(v);
  p->v = NULL;
}
void a7(struct h *p) {
  if (!p->v)
    return;
// expected-error@+1 {{the elements of 'p->v->a' may still own blocks when 'p->v->a' is released: 'p->v->a[i]' [weavec-safe:owner-leak]}}
  free(p->v->a);
  free(p->v);
  p->v = NULL;
}
