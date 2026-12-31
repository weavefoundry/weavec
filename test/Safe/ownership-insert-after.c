// RFC 0043 amendment 265: what is done with the list between 'n->next =
// p->next;' and 'p->next = n;', while both lead to one block.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct N {
  int v;
  char *WEAVEC_OWNED name;
  struct N *WEAVEC_OWNED next, *prev;
} N;
typedef struct {
  N *WEAVEC_OWNED head, *tail;
} L;
static N *WEAVEC_OWNED mk(int v) {
  N *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->v = v;
  return n;
}
static void drop(N *WEAVEC_OWNED n) {
  while (n) {
    N *t = n->next;
    free(n->name);
    free(n);
    n = t;
  }
}
static void a(L *l, N *WEAVEC_OWNED n) {
  N *p = l->head;
  while (p->next && p->next->v < n->v)
    p = p->next;
// expected-error@+1 {{'p->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  n->next = p->next;
  drop(n);
  p->next->prev = p;
  p->next = NULL;
}
static void b(L *l, N *WEAVEC_OWNED n) {
  N *p = l->head;
  while (p->next && p->next->v < n->v)
    p = p->next;
// expected-error@+1 {{'p->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  n->next = p->next;
  drop(n->next);
  n->next = NULL;
  p->next->prev = p;
  p->next = n;
}
static void c(L *l, N *WEAVEC_OWNED n) {
  N *p = l->head;
  while (p->next && p->next->v < n->v)
    p = p->next;
// expected-error@+1 {{'p->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  n->next = p->next;
  if (n->v) {
    drop(n);
    n = mk(1);
  }
  if (p->next)
    p->next->prev = n;
  p->next = n;
}
static void d(L *l, N *WEAVEC_OWNED n) {
  N *p = l->head;
  while (p->next && p->next->v < n->v)
    p = p->next;
// expected-error@+1 {{'p->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  n->next = p->next;
  if (n->v) {
    drop(n);
    n = mk(1);
    p->next = n;
  } else {
    if (p->next)
      p->next->prev = n;
    p->next = n;
  }
}
static void e(L *l, N *WEAVEC_OWNED n) {
  N *p = l->head;
  while (p->next && p->next->v < n->v)
    p = p->next;
// expected-error@+1 {{'p->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  n->next = p->next;
  if (n->v)
// expected-error@+1 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
    return;
  p->next = n;
}
static void f(L *l, N *WEAVEC_OWNED n) {
  N *p = l->head;
  while (p->next && p->next->v < n->v)
    p = p->next;
  n->next = p->next;
  N *q = p->next;
  if (q)
    q->prev = n;
  p->next = n;
}
static void g(L *l, N *WEAVEC_OWNED n) {
  N *p = l->head;
  while (p->next && p->next->v < n->v)
    p = p->next;
  n->next = p->next;
  l->head->next->v = 3;
  p->next = n;
}
static void h(L *l, N *WEAVEC_OWNED n) {
  N *p = l->head;
  while (p->next && p->next->v < n->v)
    p = p->next;
// expected-error@+1 {{'p->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  n->next = p->next;
  N *k = mk(2);
  n->next->next = k;
  p->next = n;
}
static void i(L *l, N *WEAVEC_OWNED n) {
  N *p = l->head;
  while (p->next && p->next->v < n->v)
    p = p->next;
  n->next = p->next;
  if (p->next)
    p->next->prev = n;
  else
    l->tail = n;
  n->prev = p;
  p->next = n;
}
static void j(L *l, N *WEAVEC_OWNED n) {
  N *p = l->head;
  while (p->next && p->next->v < n->v)
    p = p->next;
// expected-error@+1 {{'p->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  n->next = p->next;
  if (n->next) {
    n->next->prev = n;
// expected-error@+2 {{'n->next->next->name' may still own its block when 'n->next->next' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'n->next->next->next' may still own its block when 'n->next->next' is released [weavec-safe:owner-leak]}}
    free(n->next->next);
    n->next->next = NULL;
  }
  p->next = n;
}
static void c2(L *l, L *m, N *WEAVEC_OWNED n) {
  n->next = l->head;
// expected-error@+2 {{'l->head' is used after it was moved into 'n->next' [weavec-safe:owner-moved]}}
// expected-error@+1 {{'m->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  m->head = l->head;
  l->head = n;
}
static void c3(L *l, L *m, N *WEAVEC_OWNED n) {
  N *p = l->head;
  n->next = p->next;
// expected-error@+2 {{'l->head->next' is used after it was moved into 'n->next' [weavec-safe:owner-moved]}}
// expected-error@+1 {{'m->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  m->head = l->head->next;
  p->next = n;
}
static void c5(L *l, L *m, N *WEAVEC_OWNED n) {
  N *p = l->head;
  n->next = p->next;
  if (n->v) {
// expected-error@+1 {{'m->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    m->head = n->next;
  }
// expected-error@+1 {{'n' is moved into 'p->next' while 'n->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  p->next = n;
// expected-error@+1 {{'l->head->next->next' is left moved when 'c5' returns [weavec-safe:owner-moved]}}
}
static void c6(L *l, L *m, N *WEAVEC_OWNED n) {
  N *p = l->head;
  n->next = p->next;
  if (n->v) {
// expected-error@+2 {{'p->next' is 'l->head->next', which was moved into 'n->next' [weavec-safe:owner-moved]}}
// expected-error@+1 {{'m->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    m->head = p->next;
  }
  p->next = n;
}
void call_a(L *l, int v) { a(l, mk(v)); }
void call_b(L *l, int v) { b(l, mk(v)); }
void call_c(L *l, int v) { c(l, mk(v)); }
void call_d(L *l, int v) { d(l, mk(v)); }
void call_e(L *l, int v) { e(l, mk(v)); }
void call_f(L *l, int v) { f(l, mk(v)); }
void call_g(L *l, int v) { g(l, mk(v)); }
void call_h(L *l, int v) { h(l, mk(v)); }
void call_i(L *l, int v) { i(l, mk(v)); }
void call_j(L *l, int v) { j(l, mk(v)); }
void call_c2(L *l, L *m, int v) { c2(l, m, mk(v)); }
void call_c3(L *l, L *m, int v) { c3(l, m, mk(v)); }
void call_c5(L *l, L *m, int v) { c5(l, m, mk(v)); }
void call_c6(L *l, L *m, int v) { c6(l, m, mk(v)); }
