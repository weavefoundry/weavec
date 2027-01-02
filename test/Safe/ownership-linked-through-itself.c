// RFC 0043 amendment 371: a node that is stored through a link of its own,
// 'b->prev->next = b;', is used after it, as one that is stored through
// another local is.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct block {
  int v;
  struct block *prev;
  struct block *WEAVEC_OWNED next;
} block;
typedef struct doc {
  block *WEAVEC_OWNED first;
  block *last;
  size_t count;
} doc;
block *doc_at(doc *d WEAVEC_LIFETIMEBOUND, size_t at) {
  if (at >= d->count)
    return NULL;
  block *b = d->first;
  while (at-- > 0)
    b = b->next;
  return b;
}
void insert_at(doc *d, size_t at, block *WEAVEC_OWNED b) {
  block *next = doc_at(d, at);
  b->next = next;
  b->prev = next ? next->prev : d->last;
  if (b->prev)
    b->prev->next = b;
  else
    d->first = b;
  if (next)
    next->prev = b;
  else
    d->last = b;
}
void insert_before(doc *d, block *next, block *WEAVEC_OWNED b) {
  b->next = next;
  b->prev = next ? next->prev : d->last;
  if (b->prev)
    b->prev->next = b;
  else
    d->first = b;
  if (next)
    next->prev = b;
  else
    d->last = b;
}
void insert_walked(doc *d, size_t at, block *WEAVEC_OWNED b) {
  block *next = d->first;
  while (at-- > 0 && next)
    next = next->next;
  b->next = next;
  b->prev = next ? next->prev : d->last;
  if (b->prev)
    b->prev->next = b;
  else
    d->first = b;
  if (next)
    next->prev = b;
  else
    d->last = b;
}
void insert_between(doc *d, size_t at, block *WEAVEC_OWNED b) {
  block *next = doc_at(d, at);
  block *prev = next ? next->prev : d->last;
  b->next = next;
  b->prev = prev;
  if (prev)
    prev->next = b;
  else
    d->first = b;
  if (next)
    next->prev = b;
  else
    d->last = b;
}
void insert_or_append(doc *d, size_t at, block *WEAVEC_OWNED b) {
  block *next = doc_at(d, at);
  if (next) {
    b->next = next;
    b->prev = next->prev;
    if (b->prev)
      b->prev->next = b;
    else
      d->first = b;
    next->prev = b;
  } else {
    b->next = NULL;
    b->prev = d->last;
    if (d->last)
      d->last->next = b;
    else
      d->first = b;
    d->last = b;
  }
}
void insert_inside(doc *d, block *next, block *WEAVEC_OWNED b) {
  b->next = next;
  b->prev = next->prev;
  b->prev->next = b;
  b->v = 1;
}
void insert_neighbor_first(doc *d, block *next, block *WEAVEC_OWNED b) {
  b->next = next;
  b->prev = next->prev;
  if (next->prev)
    next->prev->next = b;
  else
    d->first = b;
  next->prev = b;
}
void append_new(doc *d, int v) {
  block *b = calloc(1, sizeof *b);
  if (!b)
    abort();
  b->v = v;
  b->prev = d->last;
  if (b->prev)
    b->prev->next = b;
  else
    d->first = b;
  d->last = b;
}
block *append_and_return(doc *d WEAVEC_LIFETIMEBOUND, int v) {
  block *b = calloc(1, sizeof *b);
  if (!b)
    abort();
  b->prev = d->last;
  if (b->prev)
    b->prev->next = b;
  else
    d->first = b;
  d->last = b;
  b->v = v;
  return b;
}
void released_again(doc *d, block *WEAVEC_OWNED b) {
  b->prev = d->last;
  b->next = NULL;
  b->prev->next = b;
// expected-error@+1 {{'b' is given up again after it was moved into 'b->prev->next' [weavec-safe:owner-moved]}}
  free(b);
}
void stored_again(doc *d, block *WEAVEC_OWNED b) {
  b->prev = d->last;
  b->next = NULL;
  b->prev->next = b;
// expected-error@+2 {{'b' is given up again after it was moved into 'b->prev->next' [weavec-safe:owner-moved]}}
// expected-error@+1 {{'d->first' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  d->first = b;
}
