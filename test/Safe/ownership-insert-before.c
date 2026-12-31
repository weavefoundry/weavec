// RFC 0043 amendment 264: a node that goes in front of another through its
// link back takes that node over: the place in front of it is compared when
// the program runs.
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
static void a1(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  c->next = at;
  c->prev = at->prev;
  if (at->prev)
    at->prev->next = c;
  else
    l->head = c;
  at->prev = c;
}
static void a2(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  c->prev = at->prev;
  if (at->prev) {
    c->next = at->prev->next;
    at->prev->next = c;
  } else {
    c->next = l->head;
    l->head = c;
  }
  at->prev = c;
}
static void a3(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  N *p = at->prev;
  c->prev = p;
  c->next = at;
  if (p)
    p->next = c;
  else
    l->head = c;
  at->prev = c;
}
static void a4(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  c->prev = at->prev;
  at->prev = c;
  c->next = at;
  if (c->prev)
    c->prev->next = c;
  else
    l->head = c;
}
static void a5(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  N **link = at->prev ? &at->prev->next : &l->head;
  c->prev = at->prev;
  at->prev = c;
  c->next = *link;
  *link = c;
}
static void a6(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  if (l->head == at) {
    c->next = at;
    at->prev = c;
    l->head = c;
  } else {
    c->next = at;
    c->prev = at->prev;
    at->prev->next = c;
    at->prev = c;
  }
}
static void s1(L *l, int v) {
  N *n = mk(v);
  N *at = l->head;
  while (at && at->v < v)
    at = at->next;
  if (!at) {
    n->prev = l->tail;
    if (l->tail)
      l->tail->next = n;
    else
      l->head = n;
    l->tail = n;
    return;
  }
  n->next = at;
  n->prev = at->prev;
  if (at->prev)
    at->prev->next = n;
  else
    l->head = n;
  at->prev = n;
}
static void s2(L *l, int v) {
  N *n = mk(v);
  N *at = l->head, *prev = NULL;
  while (at && at->v < v) {
    prev = at;
    at = at->next;
  }
  n->next = at;
  n->prev = prev;
  if (prev)
    prev->next = n;
  else
    l->head = n;
  if (at)
    at->prev = n;
  else
    l->tail = n;
}
static void s3(L *l, int v) {
  N *n = mk(v);
  if (!l->head || l->head->v >= v) {
    n->next = l->head;
    if (l->head)
      l->head->prev = n;
    else
      l->tail = n;
    l->head = n;
    return;
  }
  N *p = l->head;
  while (p->next && p->next->v < v)
    p = p->next;
  n->next = p->next;
  n->prev = p;
  if (p->next)
    p->next->prev = n;
  else
    l->tail = n;
  p->next = n;
}
static void b_a(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
// expected-error@+1 {{'c->next' is an owner and 'at' is borrowed for this call [weavec-safe:owner-source]}}
  c->next = at;
  if (at->prev)
    at->prev->next = c;
// expected-error@+1 {{'c' is used after it may have been moved into 'at->prev->next' [weavec-safe:owner-moved]}}
  at->prev = c;
}
static void b_b(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  c->next = at;
  if (at->prev)
    at->prev->next = c;
  else
    l->head = c;
  drop(c->next);
  c->next = NULL;
// expected-error@+1 {{'at' points into what 'c->next' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  at->v = 1;
}
static void b_c(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
// expected-error@+1 {{'c->next' is an owner and 'at' is borrowed for this call [weavec-safe:owner-source]}}
  c->next = at;
  drop(l->head);
  l->head = NULL;
  if (at->prev)
    at->prev->next = c;
  else
    l->head = c;
}
static int b_e(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
// expected-error@+1 {{'c->next' is an owner and 'at' is borrowed for this call [weavec-safe:owner-source]}}
  c->next = at;
  if (at->v)
// expected-error@+1 {{returning while 'c' may still own its block [weavec-safe:owner-leak]}}
    return 1;
  if (at->prev)
    at->prev->next = c;
  else
    l->head = c;
  return 0;
}
static void b_f(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  free(l->head->name);
  c->next = at;
  if (at->prev)
    at->prev->next = c;
  else
// expected-error@+1 {{'c' is moved into 'l->head' while 'c->next->name' was moved out of it and not assigned [weavec-safe:owner-moved]}}
    l->head = c;
// expected-error@+2 {{'l->head->next->name' is left moved when 'b_f' returns [weavec-safe:owner-moved]}}
// expected-error@+1 {{'l->head->name' is left moved when 'b_f' returns [weavec-safe:owner-moved]}}
}
static void b_g(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  if (at->prev)
    at->prev->next = c;
  else
    l->head = c;
  drop(l->head);
  l->head = NULL;
// expected-error@+2 {{'c' points into what 'l->head' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'c->next' is an owner and 'at' is borrowed for this call [weavec-safe:owner-source]}}
  c->next = at;
}
static void b_h(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  if (at->prev)
    at->prev->next = c;
  else
    l->head = c;
  c->prev = at->prev;
  c->next = at;
  at->prev = c;
}
static void b_j(L *l, L *m, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  c->next = at;
  if (at->prev)
    at->prev->next = c;
  else
    l->head = c;
// expected-error@+2 {{'at' is given up again after it was moved into 'c->next' [weavec-safe:owner-moved]}}
// expected-error@+1 {{'m->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  m->head = at;
}
static void b_k(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_ESCAPES u,
                N *WEAVEC_OWNED c) {
  c->next = at;
  if (u->prev)
    u->prev->next = c;
  else
    l->head = c;
  at->prev = c;
  at->v++;
}
static void b_m(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  free(at->name);
// expected-error@+1 {{'at' is moved into 'c->next' while 'at->name' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  c->next = at;
  if (at->prev)
// expected-error@+1 {{'c' is moved into 'at->prev->next' while 'c->next->name' was moved out of it and not assigned [weavec-safe:owner-moved]}}
    at->prev->next = c;
  else
// expected-error@+1 {{'c' is moved into 'l->head' while 'c->next->name' was moved out of it and not assigned [weavec-safe:owner-moved]}}
    l->head = c;
// expected-error@+1 {{'l->head->next->name' is left moved when 'b_m' returns [weavec-safe:owner-moved]}}
}
static void b_n(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  free(at->name);
  at->name = NULL;
  c->next = at;
  if (at->prev)
    at->prev->next = c;
  else
    l->head = c;
  c->next->v = 3;
  at->v = 4;
}
static void b_p(L *l, N *WEAVEC_ESCAPES at, N *WEAVEC_OWNED c) {
  c->next = at;
  if (at->prev)
    at->prev->next = c;
  else
    l->head = c;
  drop(l->head);
  l->head = NULL;
// expected-error@+1 {{'at' points into what 'l->head' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  at->v = 1;
}
static void b_q(L *l, N *WEAVEC_ESCAPES at) {
  N *c = mk(3);
  c->next = at;
  if (at->prev)
    at->prev->next = c;
  else
    l->head = c;
// expected-error@+1 {{'at' is given up again after it was moved into 'c->next' [weavec-safe:owner-moved]}}
  drop(at);
}
static void b_r(L *l, N *WEAVEC_ESCAPES at) {
  N *c = mk(3);
  for (int i = 0; i < 2; ++i) {
// expected-error@+1 {{'c' is used after it may have been moved into 'l->head' [weavec-safe:owner-moved]}}
    c->next = at;
    if (at->prev)
      at->prev->next = c;
    else
      l->head = c;
  }
// expected-error@+1 {{'c' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
static void b_s(L *l, N *WEAVEC_ESCAPES at) {
  N *c = l->head;
  c->next = at;
  if (at->prev)
    at->prev->next = c;
  else
    l->head = c;
// expected-error@+1 {{'l->head' is left moved when 'b_s' returns [weavec-safe:owner-moved]}}
}
static N *WEAVEC_OWNED b_t(L *l, N *WEAVEC_ESCAPES at) {
  N *c = mk(3);
  c->next = at;
  if (at->prev)
    at->prev->next = c;
  else
    l->head = c;
// expected-error@+1 {{'at' is given up again after it was moved into 'c->next' [weavec-safe:owner-moved]}}
  return at;
}
static void l_a(L *l, N *WEAVEC_ESCAPES at) {
  for (int i = 0; i < 3; ++i) {
    N *c = mk(i);
    c->next = at;
    c->prev = at->prev;
    if (at->prev)
      at->prev->next = c;
    else
      l->head = c;
    at->prev = c;
  }
}
static void l_b(L *l, N *WEAVEC_ESCAPES at) {
  N *c = mk(3), *d = mk(4);
  c->next = at;
  c->prev = at->prev;
  if (at->prev)
    at->prev->next = c;
  else
    l->head = c;
  at->prev = c;
  d->next = at;
  d->prev = at->prev;
  if (at->prev)
    at->prev->next = d;
  else
    l->head = d;
  at->prev = d;
  at->v = 7;
}
static void l_c(L *l, N *WEAVEC_ESCAPES at) {
  for (int i = 0; i < 3; ++i) {
    N *c = mk(i);
// expected-error@+1 {{'at' points into what 'l->head' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
    c->next = at;
    c->prev = at->prev;
    if (at->prev)
      at->prev->next = c;
    else
      l->head = c;
    at->prev = c;
    if (i == 1) {
      drop(l->head);
      l->head = NULL;
    }
  }
}
static void l_d(L *l, N *WEAVEC_ESCAPES at) {
  for (int i = 0; i < 3; ++i) {
    N *c = mk(i);
// expected-error@+1 {{'at' points into what 'c->next' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
    c->next = at;
    c->prev = at->prev;
    if (at->prev)
      at->prev->next = c;
    else
      l->head = c;
    at->prev = c;
    if (i == 1) {
      drop(c->next);
      c->next = NULL;
    }
  }
}
void call_a1(L *l, int v) { a1(l, l->head, mk(v)); }
void call_a2(L *l, int v) { a2(l, l->head, mk(v)); }
void call_a3(L *l, int v) { a3(l, l->head, mk(v)); }
void call_a4(L *l, int v) { a4(l, l->head, mk(v)); }
void call_a5(L *l, int v) { a5(l, l->head, mk(v)); }
void call_a6(L *l, int v) { a6(l, l->head, mk(v)); }
void call_s1(L *l, int v) { s1(l, v); }
void call_s2(L *l, int v) { s2(l, v); }
void call_s3(L *l, int v) { s3(l, v); }
void call_b_a(L *l, int v) { b_a(l, l->head, mk(v)); }
void call_b_b(L *l, int v) { b_b(l, l->head, mk(v)); }
void call_b_e(L *l, int v) { (void)b_e(l, l->head, mk(v)); }
void call_b_f(L *l, int v) { b_f(l, l->head, mk(v)); }
void call_b_h(L *l, int v) { b_h(l, l->head, mk(v)); }
void call_b_j(L *l, L *m, int v) { b_j(l, m, l->head, mk(v)); }
void call_b_k(L *l, int v) { b_k(l, l->head, l->head, mk(v)); }
void call_b_m(L *l, int v) { b_m(l, l->head, mk(v)); }
void call_b_n(L *l, int v) { b_n(l, l->head, mk(v)); }
void call_b_p(L *l, int v) { b_p(l, l->head, mk(v)); }
void call_b_q(L *l, int v) { b_q(l, l->head); }
void call_b_r(L *l, int v) { b_r(l, l->head); }
void call_b_s(L *l, int v) { b_s(l, l->head); }
void call_b_t(L *l, int v) { drop(b_t(l, l->head)); }
void call_l_a(L *l, int v) { l_a(l, l->head); }
void call_l_b(L *l, int v) { l_b(l, l->head); }
void call_l_c(L *l, int v) { l_c(l, l->head); }
void call_l_d(L *l, int v) { l_d(l, l->head); }
void still_there(L *l, L *m, N *x) {
  N *p = NULL, *n = NULL, *q = NULL;
  (void)q;
  (void)n;
  p = m->head;
  if (!p)
    return;
  p->next = x;
  if (x->prev) {
    x->prev->next = p;
  } else {
    l->head = p;
  }
// expected-error@+1 {{'m->head' is left moved when 'still_there' returns [weavec-safe:owner-moved]}}
}
N *WEAVEC_OWNED out(L *l, L *m, N *WEAVEC_ESCAPES x) {
  N *p;
  p = m->head;
  if (!p)
    return NULL;
  m->head = p->next;
  p->prev = x->prev;
  if (x->prev)
    x->prev->next = p;
  else
    l->head = p;
  p->next = x;
  x->prev = p;
  return NULL;
}
