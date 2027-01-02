// RFC 0043 amendment 268: the address of an owner beside the object that the
// owner is in, 'put(t, &t->root, key)': the function's body says whether it
// is right where they are one.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct N N;
struct N {
  int v;
  N *WEAVEC_OWNED l, *WEAVEC_OWNED r;
  N *next;
};
typedef struct {
  N *WEAVEC_OWNED root;
  N *WEAVEC_OWNED spare;
  int n;
  N *levels[8];
} T;
static N *WEAVEC_OWNED mk(int v) {
  N *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->v = v;
  return n;
}
static N *WEAVEC_OWNED noted(T *t, int level) {
  N *n = mk(level);
  n->next = t->levels[level];
  t->levels[level] = n;
  return n;
}
static void drop(N *WEAVEC_OWNED n) {
  if (n) {
    drop(n->l);
    drop(n->r);
    free(n);
  }
}
/* The address of an owner in `t`, or below it, beside `t`. */
static void put(T *t, N *WEAVEC_OWNED *at, int v, int level) {
  if (!*at) {
    *at = noted(t, level);
    (*at)->v = v;
    t->n++;
  } else if (level < 7)
    put(t, v < (*at)->v ? &(*at)->l : &(*at)->r, v, level + 1);
}
static int cut(T *t, N *WEAVEC_OWNED *at, int v) {
  if (!*at)
    return 0;
  if ((*at)->v == v) {
    drop(*at);
    *at = NULL;
    t->n--;
    return 1;
  }
  return cut(t, v < (*at)->v ? &(*at)->l : &(*at)->r, v);
}
static void swapped(T *t, N *WEAVEC_OWNED *at) {
  N *n = *at;
  *at = t->spare;
  t->spare = n;
}
/* It reads what `t` owns once the place that it is given was emptied. */
static int first(T *t, N *WEAVEC_OWNED *at) {
  N *r = t->root;
  if (!r)
    return 0;
  drop(*at);
  *at = NULL;
  return r->v;
}
/* The other way around. */
static int second(T *t, N *WEAVEC_OWNED *at) {
  N *n = *at;
  if (!n)
    return 0;
  drop(t->root);
  t->root = NULL;
  return n->v;
}
static int deeper(T *t, N *WEAVEC_OWNED *at) {
  if (t->root && t->root->l) {
    N *k = t->root->l;
    if (*at) {
      drop((*at)->l);
      (*at)->l = NULL;
    }
    return k->v;
  }
  return 0;
}
static void both(T *t, N *WEAVEC_OWNED *at) {
  if (!t->root && !*at) {
    *at = mk(1);
    t->root = mk(2);
  }
}
void in_place(T *t) {
  put(t, &t->root, 1, 0);
  cut(t, &t->root, 1);
  swapped(t, &t->root);
  if (t->root) {
    put(t, &t->root->l, 1, 0);
    cut(t, &t->root->l, 1);
    first(t, &t->root->l);
  }
}
// expected-error@+1 {{'t' and '&t->root' overlap, and 'first' may change owners through argument 2 [weavec-safe:call-alias]}}
int w1(T *t) { return first(t, &t->root); }
// expected-error@+1 {{'&t->root' and 't' overlap, and 'second' may change owners through argument 1 [weavec-safe:call-alias]}}
int w2(T *t) { return second(t, &t->root); }
// expected-error@+1 {{'t' and '&t->root' overlap, and 'deeper' may change owners through argument 2 [weavec-safe:call-alias]}}
int w3(T *t) { return deeper(t, &t->root); }
// expected-error@+1 {{'t' and '&t->root' overlap, and 'both' may change owners through argument 2 [weavec-safe:call-alias]}}
void w4(T *t) { both(t, &t->root); }
// expected-error@+1 {{'&t->root->l' and 't' overlap, and 'second' may change owners through argument 1 [weavec-safe:call-alias]}}
int w5(T *t) { return t->root ? second(t, &t->root->l) : 0; }
void apart(T *t, T *u) {
  first(t, &t->spare);
  second(t, &u->root);
  both(t, &t->spare);
}
