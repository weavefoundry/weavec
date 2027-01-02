// RFC 0043 amendment 221: what an iterator returns is below what the iterator
// was made of.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct rec { char *WEAVEC_OWNED name; int id; };
struct tab { struct rec *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at; size_t n; };
struct iter { struct tab *WEAVEC_BORROWED t; size_t i; };
struct citer { const struct tab *WEAVEC_BORROWED t; size_t i; };
void ext(struct tab *t);
struct rec *next(struct iter *it) { return it->i < it->t->n ? &it->t->at[it->i++] : NULL; }
static struct rec *snext(struct iter *it) { return it->i < it->t->n ? &it->t->at[it->i++] : NULL; }
static const char *cname(struct citer *it) { if (it->i >= it->t->n) return NULL; const struct rec *r = &it->t->at[it->i++]; return r->name; }
static struct tab *of(struct iter *it) { return it->t; }
struct rec *enext(struct iter *it WEAVEC_LIFETIMEBOUND);
// expected-error@+1 {{'q' was taken from 't' before the call to 'ext', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
int a1(struct tab *t) { struct iter it = {t, 0}; struct rec *q = snext(&it); ext(t); return q->id; }
// expected-error@+1 {{'q' was taken from 't' before the call to 'ext', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
int a2(struct tab *t) { struct iter it = {t, 0}; struct rec *q = enext(&it); ext(t); return q->id; }
// expected-error@+1 {{'q' was taken from 't' before the call to 'ext', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
int a3(struct tab *t) { struct citer it = {t, 0}; const char *q = cname(&it); ext(t); return q[0]; }
int a4(struct tab *t) { struct iter it = {t, 0}; int k = 0; for (struct rec *q; (q = snext(&it)); ) k += q->id; ext(t); return k; }
int a5(struct tab *t) { struct iter it = {t, 0}; struct tab *u = of(&it); ext(t); return (int)u->n; }
int a6(struct tab *t) { struct iter it = {t, 0}; struct rec *q = snext(&it); struct rec *p = snext(&it); return q->id + p->id; }
int a7(struct tab *t) { struct iter it = {t, 0}; struct rec *q = snext(&it); free(q->name); q->name = NULL; return q->id; }
int a8(struct tab *t) { struct iter it = {t, 0}; struct rec *q = enext(&it); it.i = 3; return q->id; }
struct rec *b1(void) { struct tab t = {0}; struct iter it = {&t, 0}; struct rec *q = snext(&it); return q; }
struct rec *b2(struct tab *t) { struct iter it = {t, 0}; return snext(&it); }
