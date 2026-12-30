// RFC 0043 amendment 241: the same of a function of another file whose
// parameter is declared WEAVEC_OWNED WEAVEC_ESCAPES: unless what it returned
// is null.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct E {
  int op;
  struct E *WEAVEC_OWNED l, *WEAVEC_OWNED r;
  struct E *up;
} E;
void e_free(E *WEAVEC_OWNED e);
E *WEAVEC_OWNED lit(int v);
E *WEAVEC_OWNED bin(int op, E *WEAVEC_OWNED WEAVEC_ESCAPES l,
                    E *WEAVEC_OWNED WEAVEC_ESCAPES r);
int a1(void) {
  E *l = lit(1);
  E *b = bin('+', l, NULL);
// expected-error@+1 {{'l' is used after it was moved to 'bin' [weavec-safe:owner-moved]}}
  l->up = b;
  e_free(b);
  return 0;
}
int a2(void) {
  E *l = lit(1);
  E *b = bin('+', l, NULL);
  if (!b)
    return -1;
  l->up = b;
  e_free(b);
  return 0;
}
int a3(void) {
  E *l = lit(1);
  E *b = bin('+', l, NULL);
  if (!b)
    return -1;
  e_free(b);
// expected-error@+1 {{'l' points into what 'b' owned before it was moved to 'e_free' [weavec-safe:stale-borrow]}}
  return l->op;
}
int a4(void) {
  E *l = lit(1);
  E *b = bin('+', l, NULL);
  if (!b)
// expected-error@+1 {{'l' is used after it was moved to 'bin' [weavec-safe:owner-moved]}}
    return l->op;
  e_free(b);
  return 0;
}
struct B;
struct B *WEAVEC_OWNED b_new(struct B *up, E *WEAVEC_OWNED WEAVEC_ESCAPES e);
void b_free(struct B *WEAVEC_OWNED b);
int a6(struct B *u) {
  E *l = lit(1);
  struct B *b = b_new(u, l);
  if (!b)
    return -1;
  int v = l->op;
  b_free(b);
  return v;
}
int a7(struct B *u) {
  E *l = lit(1);
  struct B *b = b_new(u, l);
  if (!b)
    return -1;
  b_free(b);
// expected-error@+1 {{'l' points into what 'b' owned before it was moved to 'b_free' [weavec-safe:stale-borrow]}}
  return l->op;
}
E *WEAVEC_OWNED a8(int n) {
  E *e = lit(0);
  while (n--) {
    E *b = bin('+', e, lit(n));
    if (!b)
      return NULL;
    e->up = b;
    e = b;
  }
  return e;
}
int a9(struct B *u) {
  E *l = lit(1);
  struct B *b = b_new(u, l);
  if (!b)
    return -1;
  int v = l->op;
  b_free(b);
  (void)u;
// expected-error@+1 {{'l' points into what 'b' owned before it was moved to 'b_free' [weavec-safe:stale-borrow]}}
  return v + l->op;
}
int b1(struct B *WEAVEC_OWNED u) {
  E *l = lit(1);
  struct B *b = b_new(u, l);
  if (!b) {
    b_free(u);
    return -1;
  }
  b_free(u);
// expected-error@+1 {{'l' points into what 'u' owned before it was moved to 'b_free' [weavec-safe:stale-borrow]}}
  int v = l->op;
  b_free(b);
  return v;
}
int b2(struct B *WEAVEC_OWNED u) {
  E *l = lit(1);
  struct B *b = b_new(u, l);
// expected-error@+1 {{'l' is used after it was moved to 'b_new' [weavec-safe:owner-moved]}}
  int v = l->op;
  b_free(b);
  b_free(u);
  return v;
}
