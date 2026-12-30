// RFC 0043 amendment 232: a pointer that may be into the block that another
// argument of the same call gives away.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct N {
  struct N *WEAVEC_OWNED next;
  struct N *WEAVEC_OWNED kids;
  int v;
} N;
int x(const N *p, N *WEAVEC_OWNED n);
static void child(N *p, N *WEAVEC_OWNED n) {
  n->next = p->kids;
  p->kids = n;
}
int one(N *WEAVEC_OWNED m, int c) {
  const N *k = c ? m : NULL;
// expected-error@+1 {{'m' is moved to 'x' (argument 2), and 'k' (argument 1) may point into it [weavec-safe:owner-moved]}}
  return x(k, m);
}
int two(N *top, N *WEAVEC_OWNED m, int c) {
  N *k = top;
  if (c)
    k = m;
// expected-error@+1 {{'m' is moved to 'child' (argument 2), and 'k' (argument 1) may point into it [weavec-safe:owner-moved]}}
  child(k, m);
  return 0;
}
int three(N *top, N *WEAVEC_OWNED m, int c) {
  N *k = top;
  if (c && m->kids)
    k = m->kids;
// expected-error@+1 {{'m' is moved to 'child' (argument 2), and 'k' (argument 1) may point into it [weavec-safe:owner-moved]}}
  child(k, m);
  return 0;
}
int four(N *WEAVEC_OWNED m) {
  N *k = m;
// expected-error@+1 {{'m' is moved to 'x' (argument 2) and passed to it again (argument 1) [weavec-safe:owner-moved]}}
  return x(k, m);
}
int five(N *top, N *WEAVEC_OWNED m, int c) {
  N *k = top;
  if (c)
    k = top->kids;
  if (!k)
    k = top;
  child(k, m);
  return 0;
}
int six(N *top, int c) {
  N *m = top->kids;
  top->kids = NULL;
  N *k = top;
  if (m && c)
    k = m;
  if (m)
// expected-error@+1 {{'m' is moved to 'child' (argument 2), and 'k' (argument 1) may point into it [weavec-safe:owner-moved]}}
    child(k, m);
  return 0;
}
int seven(N *top, int c) {
  N *m = top->kids;
  top->kids = NULL;
  N *k = top;
  if (m)
    child(k, m);
  return 0;
}
int eight(N *WEAVEC_OWNED m, int c) {
  int v = c ? m->v : 0;
  N *k = NULL;
  if (c)
    k = m;
  int r = k ? k->v : 0;
  k = NULL;
  return x(k, m) + v + r;
}
