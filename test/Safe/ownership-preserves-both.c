// RFC 0066, amendment 8: two arguments that overlap, whose parameters both
// say that nothing below them is released.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct nif {
  struct nif *WEAVEC_OWNED next;
  int addr;
};
struct route {
  struct route *WEAVEC_OWNED next;
  struct nif *nif;
};
struct stack {
  struct nif *WEAVEC_OWNED nifs;
  struct nif *WEAVEC_OWNED spare;
  struct route *WEAVEC_OWNED routes;
  struct nif * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(n) all;
  size_t n;
};
bool both(struct stack *WEAVEC_PRESERVES st, struct nif *WEAVEC_PRESERVES n);
bool look(struct stack *WEAVEC_PRESERVES st, const struct nif *n);
bool one(struct stack *WEAVEC_PRESERVES st, struct nif *n);
bool slot(struct stack *WEAVEC_PRESERVES st, struct nif * WEAVEC_OWNED * n);
int a1(struct stack *st) {
  struct nif *n = st->nifs;
  if (!n)
    return 0;
  both(st, n);
  return n->addr;
}
int a2(struct stack *st) {
  struct nif *n = st->nifs;
  if (!n)
    return 0;
  look(st, n);
  return n->addr;
}
int a3(struct stack *st) {
  struct nif *n = st->nifs;
  if (!n)
    return 0;
// expected-error@+1 {{'n' and 'st' overlap, and 'one' may change owners through argument 1 [weavec-safe:call-alias]}}
  one(st, n);
// expected-error@+1 {{'n' was taken from 'st' before the call to 'one', which may release or replace what 'st' owns [weavec-safe:stale-borrow]}}
  return n->addr;
}
void a4(struct stack *st) {
  if (st->n > 0)
// expected-error@+1 {{'st' and '&st->all[0]' overlap, and 'slot' may change owners through argument 2 [weavec-safe:call-alias]}}
    slot(st, &st->all[0]);
}
bool b1(struct stack *WEAVEC_PRESERVES st, struct nif *WEAVEC_PRESERVES n) {
  return n->addr == (st->nifs ? st->nifs->addr : 0);
}
bool b2(struct stack *WEAVEC_PRESERVES st, struct nif *WEAVEC_PRESERVES n) {
  struct nif *x = st->nifs;
  if (!x || st->spare || st->routes)
    return false;
  struct nif *rest = x->next;
  struct nif *also = n->next;
  n->next = NULL;
  x->next = NULL;
  st->spare = also;
// expected-error@+1 {{WEAVEC_PRESERVES says that a caller may give 'b2' as 'n' what 'st' owns, and then 'rest' points into what 'n->next' owned before it was replaced [weavec-safe:owner-path]}}
  st->nifs = rest;
  x->next = NULL;
  struct nif **at = &st->nifs;
  while (*at)
    at = &(*at)->next;
  *at = x;
  return true;
}
bool b3(struct stack *WEAVEC_PRESERVES st, const struct nif *n) {
  struct route *r = calloc(1, sizeof *r);
  if (!r)
    return false;
  r->next = st->routes;
  st->routes = r;
  return n->addr > 0;
}
bool b4(struct nif *WEAVEC_PRESERVES a, const struct nif *b) {
  a->addr = 3;
  return b->addr == 2;
}
bool b5(struct nif *WEAVEC_PRESERVES a, struct nif *WEAVEC_PRESERVES b) {
  struct nif *x = a->next;
  a->next = NULL;
  a->next = b->next;
// expected-error@+1 {{WEAVEC_PRESERVES says that a caller may give 'b5' as 'b' what 'a' owns, and then 'x' may be stored in its own block, as 'b' may point into it [weavec-safe:owner-path]}}
  b->next = x;
  return true;
}
