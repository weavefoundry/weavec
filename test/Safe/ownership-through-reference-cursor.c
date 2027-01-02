// A cursor over members that are references changes no owner (RFC 0043
// amendment 289).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct P {
  struct P *WEAVEC_OWNED hn;
  struct P *parent;
  struct P *kids;
  struct P *sib;
  int id;
} P;
typedef struct T {
  P *WEAVEC_OWNED b[8];
  int n;
} T;
static void unhash(T *t, P *p) {
  P *WEAVEC_OWNED *at = &t->b[p->id % 8];
  while (*at != p)
    at = &(*at)->hn;
  *at = p->hn;
  p->hn = NULL;
  t->n--;
}
static void unkid(P *p) {
  if (!p->parent)
    return;
  P **at = &p->parent->kids;
  while (*at && *at != p)
    at = &(*at)->sib;
  if (*at)
    *at = p->sib;
  p->sib = NULL;
  p->parent = NULL;
}
static void unkid2(P *p) {
  p->sib = NULL;
  p->parent = NULL;
}
static void unkid3(P *p) { p->parent->kids = p->sib; }
static void unkid4(P *p) {
  if (p->parent->kids == p)
    p->parent->kids = p->sib;
}
static void unkid5(P *p) {
  P **at = &p->parent->kids;
  *at = p->sib;
}
static void d1(T *t, P *WEAVEC_OWNED p) {
  unhash(t, p);
  free(p);
}
static void d2(T *t, P *WEAVEC_OWNED p) {
  unhash(t, p);
  unkid(p);
  free(p);
}
static void d3(T *t, P *WEAVEC_OWNED p) {
  unhash(t, p);
  unkid2(p);
  free(p);
}
static void d4(T *t, P *WEAVEC_OWNED p) {
  unhash(t, p);
  unkid3(p);
  free(p);
}
static void d5(T *t, P *WEAVEC_OWNED p) {
  unhash(t, p);
  unkid4(p);
  free(p);
}
static void d6(T *t, P *WEAVEC_OWNED p) {
  unhash(t, p);
  unkid5(p);
  free(p);
}
static void d7(T *t, P *WEAVEC_OWNED p) {
  unkid(p);
  unhash(t, p);
  free(p);
}
static void e1(T *t, P *p) {
  unhash(t, p);
  free(p);
}
static void e2(T *t, P *p) {
  unhash(t, p);
  unkid(p);
  free(p);
}
static void e7(T *t, P *p) {
  unkid(p);
  unhash(t, p);
  free(p);
}
void use(T *t, P *p) {
  switch (p->id) {
  case 1:
// expected-error@+1 {{argument 2 of 'd1' is an owner and 'p' is borrowed for this call [weavec-safe:owner-source]}}
    d1(t, p);
    break;
  case 2:
// expected-error@+1 {{argument 2 of 'd2' is an owner and 'p' is borrowed for this call [weavec-safe:owner-source]}}
    d2(t, p);
    break;
  case 3:
// expected-error@+1 {{argument 2 of 'd3' is an owner and 'p' is borrowed for this call [weavec-safe:owner-source]}}
    d3(t, p);
    break;
  case 4:
// expected-error@+1 {{argument 2 of 'd4' is an owner and 'p' is borrowed for this call [weavec-safe:owner-source]}}
    d4(t, p);
    break;
  case 5:
// expected-error@+1 {{argument 2 of 'd5' is an owner and 'p' is borrowed for this call [weavec-safe:owner-source]}}
    d5(t, p);
    break;
  case 6:
// expected-error@+1 {{argument 2 of 'd6' is an owner and 'p' is borrowed for this call [weavec-safe:owner-source]}}
    d6(t, p);
    break;
  case 7:
// expected-error@+1 {{argument 2 of 'd7' is an owner and 'p' is borrowed for this call [weavec-safe:owner-source]}}
    d7(t, p);
    break;
  case 8:
    e1(t, p);
    break;
  case 9:
    e2(t, p);
    break;
  case 10:
    e7(t, p);
    break;
  }
}
