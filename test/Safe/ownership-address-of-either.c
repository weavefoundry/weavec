// RFC 0043 amendment 272 and RFC 0042 amendment 47: the address of an owner
// that a '?:' chooses, 'put(key < n->key ? &n->left : &n->right, key)': the
// call may have changed either.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct N N;
struct N {
  int v;
  N *WEAVEC_OWNED l, *WEAVEC_OWNED r;
  N *next;
};
static N *WEAVEC_OWNED mk(int v) {
  N *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->v = v;
  return n;
}
static void drop(N *WEAVEC_OWNED n) {
  if (n) {
    drop(n->l);
    drop(n->r);
    free(n);
  }
}
static void put(N *WEAVEC_OWNED *at, int v) {
  if (!*at)
    *at = mk(v);
  else
    put(v < (*at)->v ? &(*at)->l : &(*at)->r, v);
}
static void cut(N *WEAVEC_OWNED *at, int v) {
  if (!*at)
    return;
  if ((*at)->v == v) {
    drop(*at);
    *at = NULL;
  } else
    cut(v < (*at)->v ? &(*at)->l : &(*at)->r, v);
}
static void clear(N *WEAVEC_OWNED *at) {
  drop(*at);
  *at = NULL;
}
static N *WEAVEC_OWNED take(N *WEAVEC_OWNED *at) {
  N *n = *at;
  *at = NULL;
  return n;
}
int c1(N *n, int k) {
  N *a = n->l;
  if (!a)
    return 0;
  clear(k ? &n->l : &n->r);
// expected-error@+1 {{'a' points into what 'n->l' owned before it was replaced [weavec-safe:stale-borrow]}}
  return a->v;
}
int c2(N *n, int k) {
  N *a = n->r;
  if (!a)
    return 0;
  clear(k ? &n->l : &n->r);
// expected-error@+1 {{'a' points into what 'n->r' owned before it was replaced [weavec-safe:stale-borrow]}}
  return a->v;
}
int c3(N *n, int k) {
  N *a = n->l;
  clear(k ? &n->r : &n->r->l);
  return a ? a->v : 0;
}
int c4(N *n, int k) {
  N *a = n->l;
  if (k) {
    clear(k > 1 ? &n->l : &n->r);
    return 0;
  }
  return a ? a->v : 0;
}
int c5(N *n, N *m, int k) {
  clear(k ? &n->l : &m->r);
  return n->v + m->v;
}
void c6(N *n, int k) {
  N *a = take(k ? &n->l : &n->r);
  drop(a);
  drop(n->l);
  n->l = NULL;
}
void c7(N *n, int k) {
  N *a = take(k ? &n->l : &n->r);
  drop(a);
// expected-error@+1 {{'a' is used after it was moved to 'drop' [weavec-safe:owner-moved]}}
  drop(a);
}
void c8(int k) {
  N *x = mk(1), *y = mk(2);
  clear(k ? &x : &y);
  drop(x);
  drop(y);
}
void c9(int k) {
  N *x = mk(1), *y = mk(2);
  clear(k ? &x : &y);
  drop(x);
// expected-error@+1 {{'y' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
int c10(int k) {
  N *x = mk(1), *y = mk(2);
  N *a = x;
  clear(k ? &x : &y);
// expected-error@+1 {{'a' points into what 'x' owned before it was replaced [weavec-safe:stale-borrow]}}
  int v = a->v;
  drop(x);
  drop(y);
  return v;
}
void c12(N *n, int k) {
  N *WEAVEC_OWNED *at = k ? &n->l : &n->r;
  clear(at);
  clear(k ? at : &n->l);
}
int c13(N *n, N *top, int k) {
  N *a = top->l;
  clear(k ? &n->l : &n->r);
  return a ? a->v : 0;
}
int c14(N *n, int k) {
  N *a = n->l;
  if (!a)
    return 0;
  N *b = a->r;
  clear(k ? &a->l : &n->r);
  return a->v + (b ? b->v : 0);
}
int c15(N *n, int k) {
  N *a = n->l;
  if (!a)
    return 0;
  N *b = a->l;
  if (!b)
    return 0;
  clear(k ? &a->l : &n->r);
// expected-error@+1 {{'b' points into what 'n->l->l' owned before it was replaced [weavec-safe:stale-borrow]}}
  return b->v;
}
