// RFC 0043 amendment 277: a place that is assigned to itself keeps its block:
// a local that was read from it does not take it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct r {
  char *WEAVEC_OWNED a, *WEAVEC_OWNED b;
  int k;
};
struct t {
  struct r * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n, cap;
};
void f1(struct r *r) {
  char *p = r->a;
  r->a = r->a;
  free(r->b);
// expected-error@+1 {{'p' is given up again after it was moved into 'r->a' [weavec-safe:owner-moved]}}
  r->b = p;
}
void f2(struct r *r) {
  char *p = r->a;
  r->a = r->a;
// expected-error@+1 {{'p' is given up again after it was moved into 'r->a' [weavec-safe:owner-moved]}}
  free(p);
}
void f3(struct r *r) {
  char *p = r->a;
  r->a = p;
// expected-error@+1 {{'p' is given up again after it was moved into 'r->a' [weavec-safe:owner-moved]}}
  free(p);
}
void f4(struct r *r) { r->a = r->a; }
void f5(struct r *r, struct r *q) {
  char *p = r->a;
  r->a = (r->a);
  p[0] = 1;
}
void f8(struct r *r) {
  char *p = r->a;
  char *q = r->a;
  r->a = q;
  free(r->b);
// expected-error@+1 {{'p' is given up while 'r->a' still owns its block [weavec-safe:owner-moved]}}
  r->b = p;
}
void element1(struct t *t, int i) {
  struct r *r = t->at[i];
  if (!r)
    return;
// expected-error@+1 {{'r->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  char *p = r->a;
  r->a = r->a;
  r->b = p;
}
void element5(struct t *t, int i) {
  struct r *r = t->at[i];
  if (!r)
    return;
// expected-error@+1 {{'r->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  char *p = r->a;
  free(r->b);
  r->a = r->a;
  r->b = p;
}
void element6(struct t *t, int i) {
  struct r *r = t->at[i];
  t->n--;
  if (!r)
    return;
// expected-error@+1 {{'r->a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  char *p = r->a;
  free(r->b);
  r->a = r->a;
  r->b = p;
}
void element8(struct t *t, int i) {
  struct r *r = t->at[i];
  t->n--;
  if (!r)
    return;
  char *p = r->a;
  r->a = NULL;
  free(r->b);
  r->b = p;
}
