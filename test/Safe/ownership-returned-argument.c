// RFC 0043 amendment 326: a call of a function that returns a parameter as it
// was given has the value of that argument: a tree is built by nested calls.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct N {
  int k;
  struct N *WEAVEC_OWNED kid;
  struct N *WEAVEC_OWNED next;
} N;
static N *WEAVEC_OWNED mk(int k) {
  N *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->k = k;
  return n;
}
static void drop(N *WEAVEC_OWNED n) {
  while (n) {
    N *next = n->next;
    drop(n->kid);
    free(n);
    n = next;
  }
}
static N *add(N *parent, N *WEAVEC_OWNED kid) {
  N *WEAVEC_OWNED *at = &parent->kid;
  while (*at)
    at = &(*at)->next;
  *at = kid;
  return parent;
}
static N *swap(N *n, N *with) {
  n->k = with->k;
  return with;
}
N *WEAVEC_OWNED a1(void) { return add(add(mk(1), mk(2)), mk(3)); }
N *WEAVEC_OWNED a2(void) {
  N *p = mk(1);
  add(p, add(mk(2), mk(4)));
  add(p, mk(5));
  return p;
}
N *WEAVEC_OWNED a3(void) {
  N *p = add(mk(1), mk(2));
  p = add(p, mk(3));
  return add(p, mk(4));
}
int a4(void) {
  N *p = mk(1);
  N *q = add(p, mk(2));
  int k = q->k + add(q, mk(3))->k;
  drop(p);
  return k;
}
int a5(void) {
  N root = {0};
  add(&root, mk(1))->k = 4;
  int k = root.k;
  drop(root.kid);
  return k;
}
int a6(N *l) { return add(l, mk(1))->k; }
int b1(void) {
  N *p = mk(1);
  N *q = add(p, mk(2));
  drop(p);
// expected-error@+1 {{'q' points into what 'p' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  return q->k;
}
int b2(void) {
// expected-error@+1 {{the result of 'mk' owns a block and is not kept in an owner [weavec-safe:owner-leak]}}
  add(mk(1), mk(2));
  return 0;
}
int b3(void) {
  N *p = mk(1);
  add(p, mk(2));
// expected-error@+1 {{returning while 'p' may still own its block [weavec-safe:owner-leak]}}
  return p->k;
}
int b4(void) {
  N *p = mk(1);
// expected-error@+1 {{'p' is moved to 'add' (argument 2) and passed to it again (argument 1) [weavec-safe:owner-moved]}}
  add(p, p);
  return 0;
}
int b6(void) {
  N *p = mk(1), *q = mk(2);
  add(q, add(p, mk(3)));
  drop(q);
// expected-error@+1 {{'p' is used after it was moved to 'add' [weavec-safe:owner-moved]}}
  return p->k;
}
int b7(void) {
  N *p = mk(1), *q = mk(2);
  N *r = swap(p, q);
  drop(q);
// expected-error@+1 {{'r' points into what 'q' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  int k = r->k;
  drop(p);
  return k;
}
int b8(void) {
  N *p = mk(1), *q = mk(2);
  N *r = swap(p, q);
  drop(p);
  int k = r->k;
  drop(q);
  return k;
}
int b9(void) {
  N *p = mk(1);
  drop(add(p, mk(2)));
// expected-error@+1 {{'p' is used after it was moved to 'drop' [weavec-safe:owner-moved]}}
  return p->k;
}
int c1(void) {
  N *p = mk(1), *q = mk(2);
  add(q, p);
// expected-error@+1 {{'p' is used after it was moved to 'add' [weavec-safe:owner-moved]}}
  int k = p->k;
  drop(q);
  return k;
}
int c5(void) {
  N *p = mk(1), *q = mk(2);
  add(q, add(p, mk(3)));
// expected-error@+1 {{'p' is used after it was moved to 'add' [weavec-safe:owner-moved]}}
  int k = p->k;
  drop(q);
  return k;
}
