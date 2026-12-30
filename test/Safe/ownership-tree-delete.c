// RFC 0043, amendment 224: a node of a tree that is deleted through the place
// that owns it, and a table of lists that grows.
//
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <weavec.h>

typedef struct Tree {
  int k;
  struct Tree *WEAVEC_OWNED l;
  struct Tree *WEAVEC_OWNED r;
} Tree;
void use(const Tree *t);

// Deletions of one node, by the place that owns it.
bool tree_t1(Tree * WEAVEC_OWNED * t, int k) {
  while (*t && (*t)->k != k)
    t = k < (*t)->k ? &(*t)->l : &(*t)->r;
  Tree *d = *t;
  if (!d)
    return false;
  if (!d->l)
    *t = d->r;
  else if (!d->r)
    *t = d->l;
  else {
    Tree **m = &d->r;
    while ((*m)->l)
      m = &(*m)->l;
    Tree *s = *m;
    *m = s->r;
    s->l = d->l;
    s->r = d->r;
    *t = s;
  }
  free(d);
  return true;
}
bool tree_t2(Tree * WEAVEC_OWNED * t, int k) {
  while (*t && (*t)->k != k)
    t = k < (*t)->k ? &(*t)->l : &(*t)->r;
  Tree *d = *t;
  if (!d)
    return false;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  s->l = d->l;
  s->r = d->r;
  *t = s;
  free(d);
  return true;
}
bool tree_t3(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  s->l = d->l;
  s->r = d->r;
  *t = s;
  free(d);
  return true;
}
bool tree_t4(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  s->r = d->r;
  s->l = d->l;
  *t = s;
  free(d);
  return true;
}
bool tree_t5(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  s->l = d->l;
  s->r = d->r;
  free(d);
  *t = s;
  return true;
}
bool tree_t6(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  d->k = (*m)->k;
  Tree *s = *m;
  *m = s->r;
  free(s);
  return true;
}
bool tree_t7(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  if (!d->l)
    *t = d->r;
  else {
    Tree **m = &d->r;
    while ((*m)->l)
      m = &(*m)->l;
    Tree *s = *m;
    *m = s->r;
    s->l = d->l;
    s->r = d->r;
    *t = s;
  }
  free(d);
  return true;
}
bool tree_t8(Tree * WEAVEC_OWNED * t, int k) {
  while (*t && (*t)->k != k)
    t = k < (*t)->k ? &(*t)->l : &(*t)->r;
  Tree *d = *t;
  if (!d)
    return false;
  if (!d->l) {
    *t = d->r;
  } else {
    Tree **m = &d->r;
    while ((*m)->l)
      m = &(*m)->l;
    Tree *s = *m;
    *m = s->r;
    s->l = d->l;
    s->r = d->r;
    *t = s;
  }
  free(d);
  return true;
}
bool least_a1(Tree * WEAVEC_OWNED * m) {
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  free(s);
  return true;
}
bool least_a2(Tree * WEAVEC_OWNED * m) {
  if ((*m)->l)
    return false;
  Tree *s = *m;
  *m = s->r;
  free(s);
  return true;
}
bool least_a3(Tree *d) {
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  free(s);
  return true;
}
bool least_a4(Tree *d) {
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  d->k = (*m)->k;
  Tree *s = *m;
  *m = s->r;
  free(s);
  return true;
}
bool least_a5(Tree *d) {
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  d->k = s->k;
  *m = s->r;
  free(s);
  return true;
}
bool least_a6(Tree *d) {
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  d->k = s->k;
  free(s);
  return true;
}
bool least_a7(Tree *d, Tree **o) {
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  s->r = NULL;
  d->k = s->k;
  free(s);
  return true;
}
bool least_a8(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  d->k = 1;
  free(s);
  return true;
}
bool least_a9(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  d->k = 1;
  s->l = d->l;
  s->r = d->r;
  *t = s;
  free(d);
  return true;
}
Tree *WEAVEC_OWNED least_b1(Tree *WEAVEC_OWNED d) {
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  s->l = d->l;
  s->r = d->r;
  free(d);
  return s;
}
// What must stay an error.
bool not_a1(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  Tree *x = d->r->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  free(s);
  if (x)
// expected-error@+1 {{'x' points into what '*m' owned before it was replaced [weavec-safe:stale-borrow]}}
    x->k = 1;
  return true;
}
bool not_a2(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  Tree *x = d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  free(s);
// expected-error@+1 {{'x' points into what '*m' owned before it was replaced [weavec-safe:stale-borrow]}}
  x->k = 1;
  return true;
}
bool not_a3(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  s->l = d->l;
  s->r = d->r;
  *t = s;
  free(d);
// expected-error@+1 {{'d' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  d->k = 1;
  return true;
}
bool not_a4(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  s->l = d->l;
  s->r = d->r;
  *t = s;
  free(d);
// expected-error@+1 {{'m' points into what 'd' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  if (*m)
    use(*m);
  return true;
}
bool not_a5(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  Tree *s = *m;
  if (s->l)
    return false;
  *m = s->r;
  s->l = d->l;
  s->r = d->r;
  *t = s;
  free(d);
// expected-error@+1 {{'m' points into what 'd' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  if (*m)
    use(*m);
  return true;
}
bool not_a6(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = s->r;
  s->r = d->r;
  *t = s;
// expected-error@+1 {{'d->l' may still own its block when 'd' is released [weavec-safe:owner-leak]}}
  free(d);
  return true;
}
bool not_a7(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  while ((*m)->r)
    m = &(*m)->r;
  Tree *s = *m;
  *m = s->r;
// expected-error@+1 {{'s->l' may still own its block when 's' is released [weavec-safe:owner-leak]}}
  free(s);
  return true;
}
bool not_a8(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  (*m)->l = malloc(sizeof(Tree));
  Tree *s = *m;
  *m = s->r;
// expected-error@+1 {{'s->l' may still own its block when 's' is released [weavec-safe:owner-leak]}}
  free(s);
  return true;
}
bool not_a9(Tree * WEAVEC_OWNED * t, Tree *y) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  y->l = calloc(1, sizeof(Tree));
  Tree *s = *m;
  *m = s->r;
// expected-error@+1 {{'s->l' may still own its block when 's' is released [weavec-safe:owner-leak]}}
  free(s);
  return true;
}
bool not_b1(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r || !d->l)
    return false;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  m = &d->l;
  Tree *s = *m;
  *m = s->r;
// expected-error@+1 {{'s->l' may still own its block when 's' is released [weavec-safe:owner-leak]}}
  free(s);
  return true;
}
bool not_b2(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  s->l = malloc(sizeof(Tree));
  *m = s->r;
// expected-error@+1 {{'s->l' may still own its block when 's' is released [weavec-safe:owner-leak]}}
  free(s);
  return true;
}
bool not_b4(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree *x = d->r;
  while (x->l)
    x = x->l;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *s = *m;
  *m = NULL;
// expected-error@+2 {{'s->r->l' may still own its block when 's->r' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'s->r->r' may still own its block when 's->r' is released [weavec-safe:owner-leak]}}
  free(s->r);
  free(s);
// expected-error@+1 {{'x' points into what '*m' owned before it was replaced [weavec-safe:stale-borrow]}}
  x->k = 2;
  return true;
}
bool not_b5(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree **q = &(*m)->r;
  Tree *s = *m;
  *m = s->r;
  free(s);
// expected-error@+1 {{'q' points into what '*m' owned before it was replaced [weavec-safe:stale-borrow]}}
  *q = NULL;
  return true;
}
bool not_b6(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *x = *m;
// expected-error@+2 {{'(*t)->r->l' may still own its block when '(*t)->r' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'(*t)->r->r' may still own its block when '(*t)->r' is released [weavec-safe:owner-leak]}}
  free(d->r);
  d->r = NULL;
// expected-error@+1 {{'x' points into what '(*t)->r' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  x->k = 1;
  return true;
}
bool not_b7(Tree * WEAVEC_OWNED * t) {
  Tree *d = *t;
  if (!d || !d->r)
    return false;
  Tree **m = &d->r;
  while ((*m)->l)
    m = &(*m)->l;
  *t = d->l;
// expected-error@+2 {{'d->r->l' may still own its block when 'd->r' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'d->r->r' may still own its block when 'd->r' is released [weavec-safe:owner-leak]}}
  free(d->r);
  free(d);
// expected-error@+1 {{'m' points into what 'd->r' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  (*m)->k = 1;
  return true;
}
bool not_b8(Tree * WEAVEC_OWNED * t) {
  Tree **m = t;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *n = *m;
  Tree **o = &n->r;
  Tree *s = *t;
  *t = s->r;
// expected-error@+1 {{'s->l' may still own its block when 's' is released [weavec-safe:owner-leak]}}
  free(s);
// expected-error@+1 {{'o' points into what 's' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  *o = NULL;
  return true;
}
bool not_b9(Tree * WEAVEC_OWNED * t) {
  Tree **m = t;
  while ((*m)->l)
    m = &(*m)->l;
  Tree *d = *t;
  *t = d->r;
  d->r = NULL;
  Tree *z = *m;
// expected-error@+2 {{'d->l->l' may still own its block when 'd->l' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'d->l->r' may still own its block when 'd->l' is released [weavec-safe:owner-leak]}}
  free(d->l);
  free(d);
// expected-error@+1 {{'z' points into what 'd->l' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  z->k = 1;
  return true;
}

// A table of lists that grows: a function that changes no owner is called.
typedef struct Entry {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED key;
  int val;
  struct Entry *WEAVEC_OWNED next;
} Entry;
typedef struct {
  Entry * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(n) b;
  size_t n, used;
} Map;
static uint64_t hash(const char *WEAVEC_NULL_TERMINATED s) {
  uint64_t h = 1469598103934665603u;
  for (; *s; s++)
    h = (h ^ (unsigned char)*s) * 1099511628211u;
  return h;
}
uint64_t xhash(const char *WEAVEC_NULL_TERMINATED s);
bool grow_g1(Map *m) {
  size_t n = m->n * 2;
  Entry **b = calloc(n, sizeof *b);
  if (!b)
    return false;
  for (size_t i = 0; i < m->n; i++)
    for (Entry *e = m->b[i], *next; e; e = next) {
      next = e->next;
      size_t j = hash(e->key) % n;
      e->next = b[j];
      b[j] = e;
    }
  free(m->b);
  m->b = b;
  m->n = n;
  return true;
}
bool grow_g2(Map *m) {
  size_t n = m->n * 2;
  Entry **b = calloc(n, sizeof *b);
  if (!b)
    return false;
  for (size_t i = 0; i < m->n; i++) {
    Entry *e = m->b[i];
    while (e) {
      Entry *next = e->next;
      size_t j = hash(e->key) % n;
      e->next = b[j];
      b[j] = e;
      e = next;
    }
  }
  free(m->b);
  m->b = b;
  m->n = n;
  return true;
}
bool grow_g4(Map *m) {
  size_t n = m->n * 2;
  Entry **b = calloc(n, sizeof *b);
  if (!b)
    return false;
  for (size_t i = 0; i < m->n; i++) {
// expected-error@+1 {{'m->b[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    Entry *e = m->b[i];
    while (e) {
      Entry *next = e->next;
      size_t j = xhash(e->key) % n;
      e->next = b[j];
      b[j] = e;
      e = next;
    }
  }
  free(m->b);
  m->b = b;
  m->n = n;
  return true;
}
bool grow_g5(Map *m) {
  size_t n = m->n * 2;
  Entry **b = calloc(n, sizeof *b);
  if (!b)
    return false;
  for (size_t i = 0; i < m->n; i++) {
    Entry *e = m->b[i];
    m->b[i] = NULL;
    while (e) {
      Entry *next = e->next;
      size_t j = xhash(e->key) % n;
      e->next = b[j];
      b[j] = e;
      e = next;
    }
  }
  free(m->b);
  m->b = b;
  m->n = n;
  return true;
}
static Map *shown;
static uint64_t clears(const char *WEAVEC_NULL_TERMINATED s) {
  if (shown && shown->n) {
    free(shown->b[0]);
    shown->b[0] = NULL;
  }
  return (uint64_t)s[0];
}
bool not_grown(Map *m) {
  size_t n = m->n * 2;
  Entry **b = calloc(n, sizeof *b);
  if (!b)
    return false;
  for (size_t i = 0; i < m->n; i++)
// expected-error@+1 {{'m->b[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    for (Entry *e = m->b[i], *next; e; e = next) {
      next = e->next;
      size_t j = clears(e->key) % n;
      e->next = b[j];
      b[j] = e;
    }
  free(m->b);
  m->b = b;
  m->n = n;
  return true;
}
