// RFC 0066 amendment 7, RFC 0043 amendment 203: a function of another file that
// is given nothing that owns releases nothing; one that is given what refers to
// what a WEAVEC_PRESERVES parameter owns may.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include "Inputs/ownership-preserves-calls.h"
struct node *g1(struct graph *WEAVEC_PRESERVES g WEAVEC_LIFETIMEBOUND, const struct db *db, int key) { int v = db_read(db, key); struct node *n = weavec_arena_new(&g->arena, struct node); n->value = v; return n; }
struct node *g3(struct graph *WEAVEC_PRESERVES g WEAVEC_LIFETIMEBOUND, struct db *db) { int v = db_next(db); struct node *n = weavec_arena_new(&g->arena, struct node); n->value = v; return n; }
// expected-error@+1 {{'g' is WEAVEC_PRESERVES, and 'b1' calls 'ref_next', which is given what leads to what 'g' owns, and may release it [weavec-safe:owner-path]}}
int b1(struct graph *WEAVEC_PRESERVES g, struct ref *r) { return ref_next(r) + (int)g->n; }
// expected-error@+1 {{'g' is WEAVEC_PRESERVES, and 'b2' calls 'ref_read', which is given what leads to what 'g' owns, and may release it [weavec-safe:owner-path]}}
int b2(struct graph *WEAVEC_PRESERVES g, struct ref *r) { return ref_read(r) + (int)g->n; }
int g4(struct graph *WEAVEC_PRESERVES g, struct ref *WEAVEC_PRESERVES r) { return ref_keep(r) + (int)g->n; }
int g5(struct ref *WEAVEC_PRESERVES r) { return (int)r->g->n; }
// expected-error@+1 {{'r' is WEAVEC_PRESERVES, and 'b3' releases a 'char' that 'r' owns [weavec-safe:owner-path]}}
int b3(struct ref *WEAVEC_PRESERVES r) { free(r->g->v[0]->text); r->g->v[0]->text = NULL; return 0; }
// expected-error@+1 {{WEAVEC_PRESERVES is on a parameter that points to nothing that owns a block [weavec-safe:bad-annotation]}}
int b4(struct db *WEAVEC_PRESERVES r) { return r->fd; }
int g6(struct graph *WEAVEC_PRESERVES g, struct cb *c) { return cb_run(c) + (int)g->n; }
static struct node *look(struct g2 *g WEAVEC_LIFETIMEBOUND, int key) { struct node *n = map_get(&g->map, key); if (!n) n = weavec_arena_new(&g->arena, struct node); return n; }
void g7(struct g2 *g) { struct node *a = look(g, 1); struct node *b = look(g, 2); a->key = b->key; }
static struct node *look2(struct g2 *g, int key) { struct node *n = map_get(&g->map, key); if (!n) { n = weavec_arena_new(&g->arena, struct node); map_put(&g->map, key, n); } return n; }
int g8(struct g2 *g) { return look2(g, 1)->key; }
// expected-error@+1 {{'n' was taken from 'g' before the call to 'take', which may release or replace what 'g' owns [weavec-safe:stale-borrow]}}
int g9(struct graph *g, int k) { struct node *n = g->v[k]; free(take(g, 3)); return n->key; }
// expected-error@+1 {{'c' was taken from 'o' before the call to 'own_any', which may release or replace what 'o' owns [weavec-safe:stale-borrow]}}
int g10(struct own *o) { int *c = o->cells; own_any(o); return *c; }
