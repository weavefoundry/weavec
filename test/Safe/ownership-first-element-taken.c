// RFC 0043 amendment 237: the same, where the element is named, or held in a
// local.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
#include <stdlib.h>
#include <weavec.h>
typedef struct r2 {
  struct ed *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) many;
  int n;
} r2;
struct ed {
  struct r2 *WEAVEC_OWNED c;
};
struct e2 {
  struct r2 *WEAVEC_OWNED c;
  int v;
};
void c1(struct e2 *e) {
  r2 *n = e->c;
  if (!n || !n->n)
    return;
  e->c = n->many[0].c;
  free(n->many);
  free(n);
}
void c2(struct ed *e) {
  r2 *n = e->c;
  if (!n || !n->n)
    return;
  e->c = n->many[0].c;
  free(n->many);
  free(n);
}
void c3(struct e2 *e) {
  r2 *n = e->c;
  if (!n || !n->n)
    return;
  r2 *c = n->many[0].c;
  free(n->many);
  free(n);
  e->c = c;
}
void c4(struct ed *e) {
  r2 *n = e->c;
  if (!n || !n->n)
    return;
  r2 *c = n->many[0].c;
  free(n->many);
  free(n);
  e->c = c;
}
void c5(struct e2 *e) {
  r2 *n = e->c;
  if (!n || !n->n)
    return;
  r2 *c = n->many[0].c;
  e->c = c;
  free(n->many);
  free(n);
}
void c6(struct e2 *e) {
  r2 *n = e->c;
  if (!n || !n->n)
    return;
  r2 *c = n->many[0].c;
  n->many[0].c = NULL;
  e->c = c;
  free(n->many);
  free(n);
}
