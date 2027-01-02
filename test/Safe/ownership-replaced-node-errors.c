// A node that takes the place of another: what points to the node after it,
// where that is released with its new owner (RFC 0043, amendments 336 to 340).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct node {
  int k;
  struct node *WEAVEC_OWNED first, *last;
  struct node *WEAVEC_OWNED next, *prev, *up;
};
static void node_free(struct node *WEAVEC_OWNED n) {
  if (!n)
    return;
  struct node *c = n->first;
  while (c) {
    struct node *next = c->next;
    node_free(c);
    c = next;
  }
// expected-error@+1 {{'n->next' may still own its block when 'n' is released [weavec-safe:owner-leak]}}
  free(n);
}

// The one after it is released with its new owner.
int b1(struct node *old, struct node *WEAVEC_OWNED with) {
  with->next = old->next;
// expected-error@+1 {{'with->next' is in the block that is released by 'node_free' while it may still own its block [weavec-safe:owner-leak]}}
  node_free(with);
// expected-error@+2 {{'old->next' is used after it was moved into 'with->next' [weavec-safe:owner-moved]}}
// expected-error@+1 {{'old->next' is left moved when 'b1' returns [weavec-safe:owner-moved]}}
  return old->next ? old->next->k : 0;
}
int b2(struct node *old, struct node *WEAVEC_OWNED with) {
  struct node *p = old->up;
  with->next = old->next;
  p->first = with;
  node_free(p->first);
  p->first = NULL;
// expected-error@+1 {{'old->next' is used after it was moved into 'with->next' [weavec-safe:owner-moved]}}
  return old->next->k;
}
int b3(struct node *old, struct node *WEAVEC_OWNED with) {
  struct node *p = old->up;
  with->next = old->next;
  p->first = with;
  struct node *n = old->next;
  old->next = NULL;
  node_free(p->first);
  p->first = NULL;
// expected-error@+1 {{'n' points into what 'p->first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  return n->k;
}
int ob3(struct node *old, struct node *WEAVEC_OWNED with) {
  struct node *p = old->up;
  with->next = old->next;
  old->prev->next = with;
  struct node *n = old->next;
  old->next = NULL;
  node_free(p->first);
  p->first = NULL;
// expected-error@+1 {{returning while 'old' may still own its block [weavec-safe:owner-leak]}}
  return n->k;
}
int ob4(struct node *old) {
  struct node *p = old->up;
  old->prev->next = old->next;
  struct node *n = old->next;
  old->next = NULL;
  node_free(p->first);
  p->first = NULL;
// expected-error@+1 {{returning while 'old' may still own its block [weavec-safe:owner-leak]}}
  return n->k;
}
int ob5(struct node *old, struct node *WEAVEC_OWNED with) {
  struct node *p = old->up;
  with->next = old->next;
  p->first = with;
  struct node *n = old->next;
  old->next = NULL;
  struct node *m = p->first->next;
  p->first->next = NULL;
  node_free(m);
// expected-error@+1 {{'n' points into what 'm' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  return n->k;
}
int pb1(struct node *old, struct node *WEAVEC_OWNED with) {
  struct node *p = old->up;
  p->first = with;
  node_free(p->first);
  p->first = NULL;
// expected-error@+1 {{'with' points into what 'p->first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  return with->k;
}
int pb2(struct node *old, struct node *WEAVEC_OWNED with) {
  struct node *p = old->up;
  with->next = old->next;
  p->first = with;
  struct node *n = old->next;
  node_free(p->first);
  p->first = NULL;
// expected-error@+2 {{'n' points into what 'p->first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'old->next' is left moved when 'pb2' returns [weavec-safe:owner-moved]}}
  return n->k;
}
int pb3(struct node *old, struct node *WEAVEC_OWNED with) {
  struct node *p = old->up;
  with->next = old->next;
  p->first = with;
  struct node *n = with->next;
  old->next = NULL;
  node_free(p->first);
  p->first = NULL;
// expected-error@+1 {{'n' points into what 'p->first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  return n->k;
}
int qc1(struct node *old, struct node *WEAVEC_OWNED with) {
  struct node *p = old->up;
  with->next = old->next;
  p->first = with;
  struct node *n = with->next;
  old->next = NULL;
  node_free(p->first);
  p->first = NULL;
// expected-error@+1 {{'n' points into what 'p->first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  return n->k;
}
int qc2(struct node *old, struct node *WEAVEC_OWNED with) {
  struct node *p = old->up;
  with->next = old->next;
  old->next = NULL;
  p->first = with;
  struct node *n = with->next;
  node_free(p->first);
  p->first = NULL;
// expected-error@+1 {{'n' points into what 'p->first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  return n->k;
}
int qc3(struct node *p, struct node *old, struct node *WEAVEC_OWNED with) {
  with->next = old->next;
  p->first = with;
  struct node *n = with->next;
  old->next = NULL;
// expected-error@+1 {{'p->first->next' is in the block that is released by 'node_free' while it may still own its block [weavec-safe:owner-leak]}}
  node_free(p->first);
  p->first = NULL;
// expected-error@+1 {{'n' points into what 'p->first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  return n->k;
}
int qc4(struct node *p, struct node *old, struct node *WEAVEC_OWNED with) {
  with->next = old->next;
  old->next = NULL;
  struct node *n = with->next;
// expected-error@+1 {{'with->next' is in the block that is released by 'node_free' while it may still own its block [weavec-safe:owner-leak]}}
  node_free(with);
// expected-error@+1 {{'n' points into what 'with' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  return n->k;
}

// Where a loop walks the list.
int wb1(struct node *s) {
// expected-error@+1 {{'next' points into what 'w' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  for (struct node *c = s->first, *next; c; c = next) {
    next = c->next;
    struct node *w = calloc(1, sizeof *w);
    if (!w)
      abort();
    w->next = c->next;
    c->next = NULL;
// expected-error@+1 {{'w->next' is in the block that is released by 'node_free' while it may still own its block [weavec-safe:owner-leak]}}
    node_free(w);
    if (next)
// expected-error@+1 {{'next' points into what 'w' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
      return next->k;
  }
  return 1;
}
int wb2(struct node *s) {
  struct node *c = s->first;
  struct node *next = c->next;
  struct node *w = calloc(1, sizeof *w);
  if (!w)
    abort();
  w->next = c->next;
  c->next = NULL;
  s->first = w;
  node_free(w->next);
  w->next = NULL;
// expected-error@+1 {{'next' points into what 's->first->next' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  return next->k;
}
int wb3(struct node *s) {
  struct node *c = s->last;
  struct node *next = c->next;
  struct node *w = calloc(1, sizeof *w);
  if (!w)
    abort();
// expected-error@+1 {{'c->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  w->next = c->next;
  if (c->next)
    c->next->prev = w;
// expected-error@+1 {{'c' is given up and only borrows 's->last' [weavec-safe:owner-source]}}
  node_free(c);
// expected-error@+1 {{returning while 'w' may still own its block [weavec-safe:owner-leak]}}
  return next->k;
}

// By a function.
static void lose(struct node *old, struct node *WEAVEC_OWNED with) {
  struct node *p = old->up;
  with->next = old->next;
  if (old->prev)
    old->prev->next = with;
  else
    p->first = with;
  old->next = NULL;
  node_free(old);
  node_free(p->first);
  p->first = NULL;
}
int fb1(struct node *s) {
// expected-error@+1 {{'next' was taken from '*s->first' before the call to 'lose', which may release or replace what '*s->first' owns [weavec-safe:stale-borrow]}}
  for (struct node *c = s->first, *next; c; c = next) {
    next = c->next;
    struct node *w = calloc(1, sizeof *w);
    if (!w)
      abort();
    lose(c, w);
    if (next)
// expected-error@+1 {{'next' was taken from '*s->first' before the call to 'lose', which may release or replace what '*s->first' owns [weavec-safe:stale-borrow]}}
      return next->k;
  }
  return 0;
}
static void lose2(struct node *old, struct node *WEAVEC_OWNED with) {
  with->next = old->next;
  old->next = NULL;
// expected-error@+1 {{'with->next' is in the block that is released by 'node_free' while it may still own its block [weavec-safe:owner-leak]}}
  node_free(with);
}
int fb2(struct node *s) {
// expected-error@+1 {{'next' was taken from '*s->first' before the call to 'lose2', which may release or replace what '*s->first' owns [weavec-safe:stale-borrow]}}
  for (struct node *c = s->first, *next; c; c = next) {
    next = c->next;
    struct node *w = calloc(1, sizeof *w);
    if (!w)
      abort();
    lose2(c, w);
    if (next)
// expected-error@+1 {{'next' was taken from '*s->first' before the call to 'lose2', which may release or replace what '*s->first' owns [weavec-safe:stale-borrow]}}
      return next->k;
  }
  return 0;
}
static struct node *WEAVEC_OWNED give(struct node *old,
                                      struct node *WEAVEC_OWNED with) {
  struct node *p = old->up;
  with->next = old->next;
  if (old->prev)
    old->prev->next = with;
  else
    p->first = with;
  old->next = NULL;
  node_free(old);
  struct node *r = p->first;
  p->first = NULL;
  return r;
}
int fb3(struct node *s) {
  struct node *c = s->first;
  struct node *next = c->next;
  struct node *w = calloc(1, sizeof *w);
  if (!w)
    abort();
  node_free(give(c, w));
// expected-error@+1 {{'next' was taken from '*s->first' before the call to 'give', which may release or replace what '*s->first' owns [weavec-safe:stale-borrow]}}
  return next->k;
}

// By the local that saved it.
int zb1(struct node *s) {
  struct node *c = s->first;
  struct node *next = c->next;
  struct node *w = calloc(1, sizeof *w);
  if (!w)
    abort();
  w->next = next;
  s->first = w;
  c->next = NULL;
  node_free(c);
// expected-error@+1 {{'s->first->next' is in the block that is released by 'node_free' while it may still own its block [weavec-safe:owner-leak]}}
  node_free(s->first);
  s->first = NULL;
// expected-error@+1 {{'next' points into what 's->first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  return next->k;
}
int zb2(struct node *s) {
  struct node *c = s->first;
  struct node *next = c->next;
  struct node *w = calloc(1, sizeof *w);
  if (!w)
    abort();
  w->next = next;
  c->next = NULL;
// expected-error@+1 {{'w->next' is in the block that is released by 'node_free' while it may still own its block [weavec-safe:owner-leak]}}
  node_free(w);
// expected-error@+1 {{'next' points into what 'w' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  return next->k;
}
