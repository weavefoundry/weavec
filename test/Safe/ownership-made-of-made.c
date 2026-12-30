// RFC 0043 amendment 243: a block stored below what a function returns by two
// calls.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct N {
  struct N *WEAVEC_OWNED next;
  struct N *WEAVEC_OWNED kids;
  int v;
} N;
N *WEAVEC_OWNED mk(int v);
N *WEAVEC_OWNED mk(int v) {
  N *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->v = v;
  return n;
}
N *WEAVEC_OWNED wrap(N *WEAVEC_ESCAPES WEAVEC_OWNED n);
N *WEAVEC_OWNED wrap(N *WEAVEC_ESCAPES WEAVEC_OWNED n) {
  N *p = mk(9);
  p->kids = n;
  return p;
}
N *WEAVEC_OWNED two(N *WEAVEC_ESCAPES WEAVEC_OWNED n);
N *WEAVEC_OWNED two(N *WEAVEC_ESCAPES WEAVEC_OWNED n) { return wrap(wrap(n)); }
static N *WEAVEC_OWNED two2(N *WEAVEC_ESCAPES WEAVEC_OWNED n) {
  N *a = wrap(n);
  return wrap(a);
}
static N *WEAVEC_OWNED two3(N *WEAVEC_ESCAPES WEAVEC_OWNED n) {
  return wrap(n);
}
static N *WEAVEC_OWNED two4(N *WEAVEC_ESCAPES WEAVEC_OWNED n) {
  N *a = wrap(n);
  a = wrap(a);
  return a;
}
void drop(N *WEAVEC_OWNED n);
void drop(N *WEAVEC_OWNED n) {
  while (n) {
    N *x = n->next;
    drop(n->kids);
    free(n);
    n = x;
  }
}
// expected-error@+1 {{'n' is declared WEAVEC_OWNED WEAVEC_ESCAPES, and is not below what is returned, or another parameter, on every path when 'w1' returns [weavec-safe:escape]}}
static N *WEAVEC_OWNED w1(N *WEAVEC_ESCAPES WEAVEC_OWNED n, int c) {
  N *a = wrap(n);
  if (c) {
    drop(a);
    a = mk(1);
  }
  return wrap(a);
}
// expected-error@+1 {{'n' is declared WEAVEC_OWNED WEAVEC_ESCAPES, and is not below what is returned, or another parameter, on every path when 'w2' returns [weavec-safe:escape]}}
static N *WEAVEC_OWNED w2(N *WEAVEC_ESCAPES WEAVEC_OWNED n, int c) {
  N *a = wrap(n);
  if (c) {
    drop(a->kids);
    a->kids = NULL;
  }
  return wrap(a);
}
static N *WEAVEC_OWNED w3(N *WEAVEC_ESCAPES WEAVEC_OWNED n) {
  N *a = wrap(n);
  return wrap(wrap(a));
}
static N *WEAVEC_OWNED bare(N *WEAVEC_OWNED n) {
  drop(n->kids);
  n->kids = NULL;
  return wrap(n);
}
// expected-error@+1 {{'n' is declared WEAVEC_OWNED WEAVEC_ESCAPES, and is not below what is returned, or another parameter, on every path when 'w4' returns [weavec-safe:escape]}}
static N *WEAVEC_OWNED w4(N *WEAVEC_ESCAPES WEAVEC_OWNED n) {
  N *a = wrap(n);
  return bare(a);
}
