// RFC 0043 amendment 253: the index of an element may be what a function of
// the file computes from numbers: with the same numbers it gives the same
// element again.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct T {
  struct T *WEAVEC_OWNED next;
  int v;
} T;
typedef struct H {
  T *WEAVEC_OWNED at[16];
  int size;
} H;
static int seed;
static unsigned mix(unsigned x) { return x * 31u ^ (x >> 7); }
static unsigned slot(int key) { return mix((unsigned)key) % 16u; }
static unsigned next(int key) { return (unsigned)(key + seed++) % 16u; }
static unsigned sal(int key) { return (unsigned)(key + seed) % 16u; }
static unsigned cnt(int key) {
  static int n;
  n++;
  return (unsigned)(key + n) % 16u;
}
static unsigned lp(int key) {
  unsigned h = 0;
  for (int i = 0; i < 4; i++)
    h = h * 7 + ((unsigned)key >> i);
  return h % 16;
}
T *WEAVEC_OWNED mk(int v);
void a1(H *h, int key) {
  T *e = mk(key);
  if (!e)
    return;
  e->next = h->at[slot(key)];
  h->at[slot(key)] = e;
}
void a2(H *h, int key) {
  T *e = mk(key);
  if (!e)
    return;
// expected-error@+1 {{'h->at[next(key)]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  e->next = h->at[next(key)];
  h->at[next(key)] = e;
}
void a3(H *h, int key) {
  T *e = mk(key);
  if (!e)
    return;
// expected-error@+1 {{'h->at[sal(key)]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  e->next = h->at[sal(key)];
  h->at[sal(key)] = e;
}
void a4(H *h, int key) {
  T *e = mk(key);
  if (!e)
    return;
// expected-error@+1 {{'h->at[cnt(key)]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  e->next = h->at[cnt(key)];
  h->at[cnt(key)] = e;
}
void a5(H *h, int key) {
  T *e = mk(key);
  if (!e)
    return;
  e->next = h->at[lp(key)];
  h->at[lp(key)] = e;
}
void a6(H *h, int key) {
  T *e = mk(key);
  if (!e)
    return;
// expected-error@+1 {{'h->at[slot(key)]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  e->next = h->at[slot(key)];
  h->at[slot(key + 1)] = e;
}
void a7(H *h, int key) {
  T *e = mk(key);
  if (!e)
    return;
  e->next = h->at[slot(e->v)];
  h->at[slot(e->v)] = e;
}
void a8(H *h, int key) {
  T *e = h->at[slot(key)];
  if (e) {
    h->at[slot(key)] = e->next;
    free(e);
  }
}
void a9(H *h, int key) {
// expected-error@+1 {{'h->at[slot(key)]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  T *e = h->at[slot(key)];
  if (e) {
    key++;
    h->at[slot(key)] = e->next;
    free(e);
  }
}
void b1(H *h, int key) {
  free(h->at[slot(key)]);
  h->at[slot(key)] = NULL;
}
void b2(H *h, int key) {
  T *e = h->at[slot(key)];
  free(h->at[slot(key)]);
  h->at[slot(key)] = NULL;
  if (e)
// expected-error@+1 {{'e' points into what 'h->at[...]' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    e->v = 1;
}
void b3(H *h, int key) {
// expected-error@+1 {{'h->at[slot(key)]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  T *e = h->at[slot(key)];
  if (e) {
    h->at[next(key)] = e->next;
    free(e);
  }
}
void b4(H *h, int *key) {
// expected-error@+1 {{'h->at[slot(*key)]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  T *e = h->at[slot(*key)];
  if (e) {
    *key = 3;
    h->at[slot(*key)] = e->next;
    free(e);
  }
}
void b5(H *h, int key) {
  T *e = h->at[slot(key)];
  h->at[slot(key)] = h->at[slot(key + 1)];
  h->at[slot(key + 1)] = e;
}
void b6(H *h, int key) {
  while (h->at[slot(key)]) {
    T *e = h->at[slot(key)];
    h->at[slot(key)] = e->next;
    free(e);
  }
}
