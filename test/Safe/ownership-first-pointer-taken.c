// RFC 0043 amendment 237: the same of an array of owners.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct r4 {
  struct r4 * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(n) k;
  int n;
} r4;
struct t4 {
  r4 *WEAVEC_OWNED c;
};
void f1(struct t4 *e) {
  r4 *n = e->c;
  if (!n)
    return;
  e->c = n->k[0];
// expected-error@+1 {{'n->k' may still own its block when 'n' is released [weavec-safe:owner-leak]}}
  free(n);
}
void f2(struct t4 *e) {
  r4 *n = e->c;
  if (!n)
    return;
  e->c = n->k[0];
  free(n->k);
  free(n);
}
void f3(struct t4 *e) {
  r4 *n = e->c;
  if (!n || !n->n)
    return;
  e->c = n->k[0];
// expected-error@+1 {{'n->k' may still own its block when 'n' is released [weavec-safe:owner-leak]}}
  free(n);
}
void f4(struct t4 *e) {
  r4 *n = e->c;
  if (!n)
    return;
  r4 *c = n->k[0];
  e->c = c;
  free(n->k);
  free(n);
}
void f5(struct t4 *e) {
  r4 *n = e->c;
  if (!n)
    return;
  e->c = n->k[0];
  n->k[0] = NULL;
  free(n->k);
  free(n);
}
