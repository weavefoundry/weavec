// RFC 0043 amendment 227: trees, changed through cursors and through their
// nodes. A release ends the borrows of what the types say its block may hold,
// a cursor may still be where it started, and a swap that forgets its null
// case leaves one block in two places.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

typedef struct Tree {
  int v;
  char *WEAVEC_OWNED s;
  struct Tree *WEAVEC_OWNED l;
  struct Tree *WEAVEC_OWNED r;
} Tree;
void use(const Tree *t);
typedef struct In {
  char *WEAVEC_OWNED s;
  struct In *WEAVEC_OWNED n;
} In;
typedef struct Out {
  In in;
  In *WEAVEC_OWNED more;
} Out;
void clear(Tree *WEAVEC_OWNED t);

char d1_a(Tree * WEAVEC_OWNED * root) {
  Tree *a = *root;
  if (!a || !a->r)
    return 0;
  Tree *WEAVEC_OWNED *pp = &a->r;
  Tree *n = *pp;
  free(a->r->s);
// expected-error@+1 {{'n->s' is '(*root)->r->s', which was released by 'free' [weavec-safe:owner-moved]}}
  char c = n->s ? *n->s : 0;
  a->r->s = NULL;
  return c;
}
char d2_a(Tree * WEAVEC_OWNED * root) {
  Tree *a = *root;
  if (!a || !a->r)
    return 0;
  Tree *WEAVEC_OWNED *pp = root;
  while (*pp && (*pp)->v)
    pp = &(*pp)->l;
  free(a->s);
// expected-error@+1 {{'(*pp)->s' may be '(*root)->s', which was released by 'free' [weavec-safe:owner-moved]}}
  char c = *pp && (*pp)->s ? *(*pp)->s : 0;
  a->s = NULL;
  return c;
}
char d3_a(Tree * WEAVEC_OWNED * root) {
  Tree *a = *root;
  if (!a || !a->r)
    return 0;
  Tree *b = a;
  while (b->l)
    b = b->l;
  free(a->s);
// expected-error@+1 {{'b->s' may be '(*root)->s', which was released by 'free' [weavec-safe:owner-moved]}}
  char c = b->s ? *b->s : 0;
  a->s = NULL;
  return c;
}
void d4_a(Tree * WEAVEC_OWNED * root) {
  Tree *a = *root;
  if (!a || !a->r)
    return;
  Tree *WEAVEC_OWNED *pp = &a->r;
  while ((*pp)->l)
    pp = &(*pp)->l;
clear:
  free(a->r->s);
  a->r->s = NULL;
  if (a->r->l)
    goto clear;
  use(*pp);
}
void d5_a(Tree * WEAVEC_OWNED * root) {
  Tree *a = *root;
  if (!a || !a->r)
    return;
  Tree *WEAVEC_OWNED *pp = &a->r;
  while ((*pp)->l)
    pp = &(*pp)->l;
  Tree *t = a->r;
  a->r = NULL;
  free(t->s);
// expected-error@+3 {{'t->l->s' may still own its block when 't->l' is released [weavec-safe:owner-leak]}}
// expected-error@+2 {{'t->l->l' may still own its block when 't->l' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'t->l->r' may still own its block when 't->l' is released [weavec-safe:owner-leak]}}
  free(t->l);
// expected-error@+3 {{'t->r->s' may still own its block when 't->r' is released [weavec-safe:owner-leak]}}
// expected-error@+2 {{'t->r->l' may still own its block when 't->r' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'t->r->r' may still own its block when 't->r' is released [weavec-safe:owner-leak]}}
  free(t->r);
  free(t);
// expected-error@+1 {{'pp' points into what 't->l' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  use(*pp);
}
char d6_a(Tree * WEAVEC_OWNED * root) {
  Tree *a = *root;
  if (!a || !a->r)
    return 0;
  Tree *b = a->r;
  while (b->l)
    b = b->l;
  free(a->r->s);
// expected-error@+1 {{'b->s' may be '(*root)->r->s', which was released by 'free' [weavec-safe:owner-moved]}}
  char c = b->s ? *b->s : 0;
  a->r->s = NULL;
  return c;
}
char d7_a(Tree * WEAVEC_OWNED * root) {
  Tree *a = *root;
  if (!a || !a->r)
    return 0;
  Tree *WEAVEC_OWNED *pp = &a->r;
  while ((*pp)->l)
    pp = &(*pp)->l;
  free(a->r->s);
// expected-error@+1 {{'(*pp)->s' may be '(*root)->r->s', which was released by 'free' [weavec-safe:owner-moved]}}
  char c = (*pp)->s ? *(*pp)->s : 0;
  a->r->s = NULL;
  return c;
}
char d8_a(Tree * WEAVEC_OWNED * root, int k) {
  Tree *a = *root;
  if (!a || !a->r)
    return 0;
  Tree *WEAVEC_OWNED *pp = &a->r;
  if (k)
    pp = root;
  Tree *b = *pp;
  free(a->s);
// expected-error@+1 {{'b->s' may be '(*root)->s', which was released by 'free' [weavec-safe:owner-moved]}}
  char c = b->s ? *b->s : 0;
  a->s = NULL;
  return c;
}
char d9_a(Out *o, int k) {
  In *i = &o->in;
  if (k && o->more)
    i = o->more;
  free(o->in.s);
// expected-error@+1 {{'i->s' may be 'o->in.s', which was released by 'free' [weavec-safe:owner-moved]}}
  char c = i->s ? *i->s : 0;
  o->in.s = NULL;
  return c;
}
char d1_b(Out *o) {
  In *i = &o->in;
  free(o->in.s);
// expected-error@+1 {{'i->s' is 'o->in.s', which was released by 'free' [weavec-safe:owner-moved]}}
  char c = i->s ? *i->s : 0;
  o->in.s = NULL;
  return c;
}
char d2_b(Out *o, int k) {
  In *i = &o->in;
  if (k)
    i = o->more;
  free(o->in.s);
// expected-error@+1 {{'i->s' may be 'o->in.s', which was released by 'free' [weavec-safe:owner-moved]}}
  char c = i->s ? *i->s : 0;
  o->in.s = NULL;
  return c;
}
char d3_b(Out *o, int k) {
  In *i = &o->in;
  if (k && o->more)
    i = o->more;
  free(o->in.s);
// expected-error@+1 {{'i->s' may be 'o->in.s', which was released by 'free' [weavec-safe:owner-moved]}}
  char c = *i->s;
  o->in.s = NULL;
  return c;
}
char d4_b(Out *o, int k) {
  In *i = k ? &o->in : o->more;
  free(o->in.s);
// expected-error@+1 {{'i->s' may be 'o->in.s', which was released by 'free' [weavec-safe:owner-moved]}}
  char c = *i->s;
  o->in.s = NULL;
  return c;
}
char d5_b(In *a, In *b, int k) {
  In *i = k ? a : b;
  free(a->s);
// expected-error@+1 {{'i->s' may be 'a->s', which was released by 'free' [weavec-safe:owner-moved]}}
  char c = *i->s;
  a->s = NULL;
  return c;
}
char d6_b(In *a, int k) {
  In *i = a;
  if (k)
    i = a->n;
  free(a->s);
// expected-error@+1 {{'i->s' may be 'a->s', which was released by 'free' [weavec-safe:owner-moved]}}
  char c = *i->s;
  a->s = NULL;
  return c;
}
char d7_b(Out *o, int k) {
  In *i;
  if (k)
    i = o->more;
  else
    i = &o->in;
  char *p = o->in.s;
  o->in.s = NULL;
  free(p);
  char c = *i->s;
  return c;
}
int d1_c(Tree *a, int k) {
  Tree *WEAVEC_OWNED *pp = k ? &a->l : &a->r;
  Tree *b = *pp;
  clear(a->l);
  a->l = NULL;
// expected-error@+1 {{'b' points into what 'a->l' owned before it was moved to 'clear' [weavec-safe:stale-borrow]}}
  return b ? b->v : 0;
}
int d2_c(Tree *a, int k) {
  Tree *WEAVEC_OWNED *pp = &a->r;
  if (k)
    pp = &a->l;
  Tree *b = *pp;
  clear(a->l);
  a->l = NULL;
// expected-error@+1 {{'b' points into what 'a->l' owned before it was moved to 'clear' [weavec-safe:stale-borrow]}}
  return b ? b->v : 0;
}
int d3_c(Tree *a, int k) {
  Tree *WEAVEC_OWNED *pp = &a->r;
  while (*pp && k--)
    pp = &(*pp)->l;
  clear(a->r);
  a->r = NULL;
// expected-error@+1 {{'pp' points into what 'a->r' owned before it was moved to 'clear' [weavec-safe:stale-borrow]}}
  return *pp ? (*pp)->v : 0;
}
int d4_c(Tree *a, int k) {
  Tree *b = a->r;
  if (k)
    b = a->l;
  clear(a->l);
  a->l = NULL;
// expected-error@+1 {{'b' points into what 'a->l' owned before it was moved to 'clear' [weavec-safe:stale-borrow]}}
  return b ? b->v : 0;
}
int d5_c(Tree *a, int k) {
  Tree *b = a;
  if (k)
    b = a->l;
  clear(a->l);
  a->l = NULL;
// expected-error@+1 {{'b' points into what 'a->l' owned before it was moved to 'clear' [weavec-safe:stale-borrow]}}
  return b ? b->v : 0;
}
int d6_c(Tree *a, int k) {
  Tree *WEAVEC_OWNED *pp = &a->r;
  while (*pp && k--)
    pp = &(*pp)->l;
  Tree *b = *pp;
  clear(a->r);
  a->r = NULL;
// expected-error@+1 {{'b' points into what 'a->r' owned before it was moved to 'clear' [weavec-safe:stale-borrow]}}
  return b ? b->v : 0;
}
int a1_c(Tree *a, int k) {
  Tree *WEAVEC_OWNED *pp = &a->r;
  while (*pp && k--)
    pp = &(*pp)->l;
  Tree *b = *pp;
  clear(a->l);
  a->l = NULL;
  return b ? b->v : 0;
}
int a2_c(Tree *a) {
  Tree *WEAVEC_OWNED *pp = &a->r;
  Tree *b = *pp;
  clear(a->l);
  a->l = NULL;
  return b ? b->v : 0;
}
void a1_d(Tree *a) {
  if (!a->r)
    return;
  Tree *WEAVEC_OWNED *pp = &a->r;
  while ((*pp)->l)
    pp = &(*pp)->l;
  Tree *b = *pp;
  *pp = b->r;
  free(b->s);
  free(b);
}
void a2_d(Tree *a) {
  if (!a->r)
    return;
  Tree *WEAVEC_OWNED *pp = &a->r;
  while ((*pp)->l)
    pp = &(*pp)->l;
  char *t = a->s;
  a->s = t;
  Tree *b = *pp;
  *pp = b->r;
  free(b->s);
  free(b);
}
void a3_d(Tree *a) {
  if (!a->r)
    return;
  Tree *WEAVEC_OWNED *pp = &a->r;
  while ((*pp)->l)
    pp = &(*pp)->l;
  free((*pp)->s);
  (*pp)->s = NULL;
  Tree *b = *pp;
  *pp = b->r;
  free(b->s);
  free(b);
}
void a4_d(Tree *a) {
  if (!a->r)
    return;
  Tree *WEAVEC_OWNED *pp = &a->r;
  while ((*pp)->l)
    pp = &(*pp)->l;
  char *t = a->s;
  a->s = (*pp)->s;
  (*pp)->s = t;
  Tree *b = *pp;
  *pp = b->r;
  free(b->s);
  free(b);
}
void a5_d(Tree *a) {
  if (!a->r)
    return;
  Tree *b = a->r;
  while (b->l)
    b = b->l;
  char *t = a->s;
  a->s = b->s;
  b->s = t;
  if (b->r)
    b->r->v = 0;
}
void a6_d(Tree *a, Tree *b) {
  if (!b || b->l)
    return;
  char *t = a->s;
  a->s = b->s;
  b->s = t;
  free(b->s);
  b->s = NULL;
  if (b->r)
    b->r->v = 0;
}
void b1_d(Tree *a, Tree *o) {
  if (!a->r)
    return;
  Tree *WEAVEC_OWNED *pp = &a->r;
  while ((*pp)->l)
    pp = &(*pp)->l;
  Tree *q = a;
  while (q->r)
    q = q->r;
  q->l = calloc(1, sizeof *q);
  Tree *b = *pp;
  *pp = b->r;
  free(b->s);
// expected-error@+1 {{'b->l' may still own its block when 'b' is released [weavec-safe:owner-leak]}}
  free(b);
}
void b2_d(Tree *a) {
  if (!a->r)
    return;
  Tree *WEAVEC_OWNED *pp = &a->r;
  while ((*pp)->l)
    pp = &(*pp)->l;
  a->r->l = calloc(1, sizeof *a);
// expected-error@+1 {{'pp' points into what 'a->r->l' owned before it was replaced [weavec-safe:stale-borrow]}}
  Tree *b = *pp;
  *pp = b->r;
  free(b->s);
// expected-error@+1 {{'b->l' may still own its block when 'b' is released [weavec-safe:owner-leak]}}
  free(b);
}
void b1_e(Tree *x) {
  char *p = x->s;
  if (x->l) {
    x->s = x->l->s;
    if (p) {
      x->l->s = p;
    }
  }
// expected-error@+1 {{'x->l->s' is left moved when 'b1_e' returns [weavec-safe:owner-moved]}}
}
void b2_e(Tree *x) {
  if (!x->l)
    return;
  char *p = x->s;
  x->s = x->l->s;
  if (p)
    x->l->s = p;
// expected-error@+1 {{'x->l->s' is left moved when 'b2_e' returns [weavec-safe:owner-moved]}}
}
void b3_e(Tree *x, Tree *y) {
  char *p = x->s;
  x->s = y->s;
  if (p)
    y->s = p;
// expected-error@+1 {{'y->s' is left moved when 'b3_e' returns [weavec-safe:owner-moved]}}
}
void b4_e(Tree *x, Tree *y) {
  char *p = x->s;
  if (!p)
    return;
  x->s = y->s;
  if (x->v)
    y->s = p;
// expected-error@+2 {{'p' goes out of scope while it may still own its block, when 'x->v' is 0 [weavec-safe:owner-leak]}}
// expected-error@+1 {{'y->s' is left moved when 'b4_e' returns [weavec-safe:owner-moved]}}
}
void a1_e(Tree *x, Tree *y) {
  char *p = x->s;
  x->s = y->s;
  if (p)
    y->s = p;
  else
    y->s = NULL;
}
void a2_e(Tree *x, Tree *y) {
  char *p = x->s;
  x->s = NULL;
  if (p) {
    free(y->s);
    y->s = p;
  }
}
void b1_f(Tree *x, Tree *y) {
  char *p = x->s;
  x->s = y->s;
  if (!p)
// expected-error@+1 {{'y->s' is left moved when 'b1_f' returns [weavec-safe:owner-moved]}}
    return;
  y->s = p;
}
void b2_f(Tree *x, Tree *y) {
  char *p = x->s;
  x->s = y->s;
  if (p)
    y->s = p;
  else
    x->v = 1;
// expected-error@+1 {{'y->s' is left moved when 'b2_f' returns [weavec-safe:owner-moved]}}
}
void b3_f(Tree *x, Tree *y) {
  char *p = x->s;
  x->s = y->s;
  if (p != NULL) {
    y->s = p;
    return;
  }
// expected-error@+1 {{'y->s' is left moved when 'b3_f' returns [weavec-safe:owner-moved]}}
}
void b4_f(Tree *x, Tree *y, char *WEAVEC_OWNED p) {
// expected-error@+1 {{'x->s' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  x->s = y->s;
  if (p)
    y->s = p;
// expected-error@+1 {{'y->s' is left moved when 'b4_f' returns [weavec-safe:owner-moved]}}
}
void a1_f(Tree *x, Tree *y) {
  char *p = x->s;
  if (!p)
    return;
  x->s = y->s;
  if (p)
    y->s = p;
}
void a2_f(Tree *x, Tree *y) {
  char *p = x->s;
  if (!p)
    return;
  x->s = y->s;
  y->s = p;
}
void a3_f(Tree *x) {
  char *p = x->s;
  x->s = NULL;
  if (p)
    free(p);
}
void a4_f(Tree *x, Tree *y) {
  Tree *p = x->l;
  x->l = y->l;
  y->l = NULL;
  if (p) {
    free(p->s);
    if (p->l || p->r)
      abort();
    free(p);
  }
}
void a5_f(Tree *x) {
  Tree *p = x->l;
  if (p) {
    x->l = p->l;
    free(p->s);
    if (p->r)
      abort();
    free(p);
  }
}
