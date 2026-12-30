// Amendment 260: a node that a function returns is one that it was given, and
// its link is compared with null when the program runs; and two nodes leave a
// list at once.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct n {
  int k;
  struct n *WEAVEC_OWNED c;
  struct n *WEAVEC_OWNED next;
} n;
static n *WEAVEC_OWNED meld(n *WEAVEC_OWNED a, n *WEAVEC_OWNED b) {
  if (!a)
    return b;
  if (!b)
    return a;
  if (b->k < a->k) {
    n *t = a;
    a = b;
    b = t;
  }
  b->next = a->c;
  a->c = b;
  return a;
}
static n *WEAVEC_OWNED a1(n *WEAVEC_OWNED f) {
  n *pairs = NULL;
  while (f) {
    n *a = f;
    n *b = a->next;
    n *rest = b ? b->next : NULL;
    a->next = NULL;
    if (b)
      b->next = NULL;
    n *m = meld(a, b);
    m->next = pairs;
    pairs = m;
    f = rest;
  }
  return pairs;
}
static n *WEAVEC_OWNED a2(n *WEAVEC_OWNED f) {
  n *pairs = NULL;
  while (f) {
    n *a = f;
    n *b = a->next;
    n *rest = NULL;
    if (b) {
      rest = b->next;
      b->next = NULL;
    }
    a->next = NULL;
    n *m = meld(a, b);
    m->next = pairs;
    pairs = m;
    f = rest;
  }
  return pairs;
}
static n *WEAVEC_OWNED a3(n *WEAVEC_OWNED f) {
  n *root = NULL;
  while (f) {
    n *a = f;
    n *b = a->next;
    if (!b)
      return meld(root, a);
    n *rest = b->next;
    a->next = NULL;
    b->next = NULL;
    root = meld(root, meld(a, b));
    f = rest;
  }
  return root;
}
static n *WEAVEC_OWNED n1(n *WEAVEC_OWNED a, n *WEAVEC_OWNED b) {
  b->next = a->c;
  a->c = b;
  return a;
}
static n *WEAVEC_OWNED n2(n *WEAVEC_OWNED a, n *WEAVEC_OWNED b) {
  if (!a)
    return b;
  if (!b)
    return a;
  b->next = a->c;
  a->c = b;
  return a;
}
static n *WEAVEC_OWNED n3(n *WEAVEC_OWNED a, n *WEAVEC_OWNED b) {
  if (b->k < a->k) {
    n *t = a;
    a = b;
    b = t;
  }
  b->next = a->c;
  a->c = b;
  return a;
}
static n *WEAVEC_OWNED h1(n *WEAVEC_OWNED a, n *WEAVEC_OWNED b,
                          n *WEAVEC_OWNED p) {
  n *m = n1(a, b);
  if (!m)
    return p;
  m->next = p;
  return m;
}
static n *WEAVEC_OWNED h2(n *WEAVEC_OWNED a, n *WEAVEC_OWNED b,
                          n *WEAVEC_OWNED p) {
  n *m = n2(a, b);
  if (!m)
    return p;
  m->next = p;
  return m;
}
static n *WEAVEC_OWNED h3(n *WEAVEC_OWNED a, n *WEAVEC_OWNED b,
                          n *WEAVEC_OWNED p) {
  n *m = n3(a, b);
  if (!m)
    return p;
  m->next = p;
  return m;
}
typedef struct m {
  int k;
  struct m *WEAVEC_OWNED next;
} m;
static m *WEAVEC_OWNED c1(m *WEAVEC_OWNED a) {
  m *b = a->next;
  m *rest = b ? b->next : NULL;
  a->next = NULL;
  if (b)
    b->next = NULL;
  free(a);
  free(b);
  return rest;
}
static m *WEAVEC_OWNED c2(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *rest = b->next;
  a->next = NULL;
  b->next = NULL;
  free(a);
  free(b);
  return rest;
}
static m *WEAVEC_OWNED c3(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *rest = b->next;
  b->next = NULL;
  a->next = NULL;
  free(a);
  free(b);
  return rest;
}
static m *WEAVEC_OWNED c4(m *WEAVEC_OWNED f) {
  m *a = f;
  m *b = a->next;
  if (!b)
// expected-error@+2 {{'f' is given up again after it was moved into 'a' [weavec-safe:owner-moved]}}
// expected-error@+1 {{returning while 'a' may still own its block [weavec-safe:owner-leak]}}
    return f;
  m *rest = b->next;
  a->next = NULL;
  b->next = NULL;
  free(a);
  free(b);
  return rest;
}
static m *WEAVEC_OWNED c5(m *WEAVEC_OWNED f) {
  m *a = f;
  m *b = a->next;
  if (!b)
    return f;
  m *rest = b->next;
  a->next = NULL;
  b->next = NULL;
  f = rest;
  free(a);
  free(b);
  return f;
}
static m *WEAVEC_OWNED c6(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *rest = b->next;
  a->next = NULL;
  free(a);
  free(b);
  return rest;
}
static m *WEAVEC_OWNED c7(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *rest = b->next;
  a->next = NULL;
  free(a);
  b->k = 1;
  b->next = NULL;
// expected-error@+1 {{'rest->next' may still own its block when 'rest' is released [weavec-safe:owner-leak]}}
  free(rest);
  return b;
}
static m *WEAVEC_OWNED c8(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *rest = b->next;
  a->next = NULL;
  free(a);
// expected-error@+1 {{'b->next' may still own its block when 'b' is released [weavec-safe:owner-leak]}}
  free(b);
  if (rest)
// expected-error@+1 {{'rest' points into what 'b' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    rest->k = 1;
  return NULL;
}
static m *WEAVEC_OWNED d1(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *rest = b->next;
  a->next = NULL;
// expected-error@+1 {{'rest->next' may still own its block when 'rest' is released [weavec-safe:owner-leak]}}
  free(rest);
// expected-error@+2 {{'b' is returned while 'b->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
// expected-error@+1 {{returning while 'a' may still own its block [weavec-safe:owner-leak]}}
  return b;
}
static m *WEAVEC_OWNED d2(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *rest = b->next;
  a->next = rest;
  b->next = a;
  return b;
}
static m *WEAVEC_OWNED d3(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *rest = b->next;
  b->next = a;
  a->next = rest;
  return b;
}
static m *WEAVEC_OWNED e1(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *rest = b->next;
  a->next = NULL;
  b->next = NULL;
  b->next = a;
// expected-error@+1 {{'rest->next' may still own its block when 'rest' is released [weavec-safe:owner-leak]}}
  free(rest);
  return b;
}
static m *WEAVEC_OWNED e2(m *WEAVEC_OWNED a, m *WEAVEC_OWNED x) {
  m *b = a->next;
  if (!b) {
    free(x);
    return a;
  }
  m *rest = b->next;
  a->next = NULL;
  b->next = x;
// expected-error@+1 {{'b->next' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  b->next = NULL;
  free(a);
  free(b);
  return rest;
}
static m *WEAVEC_OWNED e3(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *rest = b->next;
  a->next = NULL;
  b->next = NULL;
  free(a);
  free(b);
  if (rest)
// expected-error@+1 {{'rest' points into what 'b->next' owned before it was replaced [weavec-safe:stale-borrow]}}
    rest->k = 1;
  return NULL;
}
static m *WEAVEC_OWNED e4(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *rest = b->next;
  a->next = NULL;
  b->next = NULL;
  free(a);
  free(b);
  if (rest)
    rest->k = 1;
  return rest;
}
static m *WEAVEC_OWNED e5(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *c = b->next;
  if (!c)
    return a;
  m *d = c->next;
  a->next = NULL;
  b->next = NULL;
  c->next = NULL;
  free(a);
  free(b);
  free(c);
  return d;
}
static m *WEAVEC_OWNED e6(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *c = b->next;
  if (!c)
    return a;
  m *d = c->next;
  c->next = NULL;
  a->next = NULL;
  b->next = NULL;
  free(a);
  free(b);
  free(c);
  return d;
}
static m *WEAVEC_OWNED g1(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *c = b->next;
  if (!c)
    return a;
  m *d = c->next;
  a->next = d;
  b->next = NULL;
  c->next = a;
  free(b);
  return c;
}
static m *WEAVEC_OWNED g2(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *c = b->next;
  if (!c)
    return a;
  m *d = c->next;
  a->next = NULL;
  b->next = a;
  c->next = b;
  if (d)
// expected-error@+1 {{'d' points into what 'c->next' owned before it was replaced [weavec-safe:stale-borrow]}}
    d->k = 1;
  return c;
}
static m *WEAVEC_OWNED g3(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *c = a->next;
  m *d = c->next;
  a->next = NULL;
  c->next = NULL;
  free(a);
// expected-error@+1 {{'b' is given up while 'a->next' still owns its block [weavec-safe:owner-moved]}}
  free(b);
// expected-error@+1 {{'d->next' may still own its block when 'd' is released [weavec-safe:owner-leak]}}
  free(d);
  return c;
}
static m *WEAVEC_OWNED g4(m *WEAVEC_OWNED a) {
  m *b = a->next;
  if (!b)
    return a;
  m *c = a->next;
  m *d = c->next;
  a->next = NULL;
  c->next = NULL;
  free(a);
// expected-error@+1 {{'b->next' may still own its block when 'b' is released [weavec-safe:owner-leak]}}
  free(b);
// expected-error@+2 {{'d' points into what 'b' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'d' is given up while 'c->next' still owns its block [weavec-safe:owner-moved]}}
  return d;
}
