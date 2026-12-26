// RFC 0066: `WEAVEC_PRESERVES`: what a call leaves of what its argument owns,
// for a function that another file defines.
// RUN: %weavec_cc -fweavec-safe -fsyntax-only -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  int op;
  char *WEAVEC_OWNED name;
  struct node *left, *right;
};
struct pool {
  struct node *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(room) nodes;
  size_t used, room;
};
struct node *node_new(struct pool *WEAVEC_PRESERVES p WEAVEC_LIFETIMEBOUND, int op);
struct node *node_any(struct pool *p WEAVEC_LIFETIMEBOUND, int op);
char *WEAVEC_OWNED pool_text(struct pool *WEAVEC_PRESERVES p);
void pool_add(struct pool *WEAVEC_PRESERVES p, struct node *WEAVEC_OWNED n);
void pool_join(struct pool *WEAVEC_PRESERVES to, struct pool *from);
void pool_clear(struct pool *WEAVEC_DROPS p);

// Callers.
int kept(struct pool *p, struct node *WEAVEC_OWNED other) {
  struct node *a = node_new(p, 1);
  struct node *b = node_new(p, 2);
  a->left = b;
  char *text = pool_text(p);
  free(text);
  pool_add(p, other);
  return a->op + b->op;
}
int ended(struct pool *p) {
  struct node *a = node_any(p, 1);
  node_any(p, 2);
  return a->op; // expected-error {{'a' was taken from 'p' before the call to 'node_any', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
}
int cleared(struct pool *p) {
  struct node *a = node_new(p, 1);
  pool_clear(p);
  return a->op; // expected-error {{'a' was taken from 'p' before the call to 'pool_clear'}}
}
// (Another argument may be changed as before.)
int joined(struct pool *p, struct pool *q) {
  struct node *a = node_new(p, 1);
  struct node *b = node_new(q, 1);
  pool_join(p, q);
  return a->op + // expected-error {{'a' was taken from 'p' before the call to 'pool_join'}}
         b->op;  // expected-error {{'b' was taken from 'q' before the call to 'pool_join'}}
}
// A table of pointers may have moved.
int slot(struct pool *p) {
  struct node **s = &p->nodes[0];
  node_new(p, 2);
  return *s != NULL; // expected-error {{'s' was taken from 'p' before the call to 'node_new'}}
}
// So may what a struct points into, if one of its members can.
struct reader {
  const struct pool *WEAVEC_BORROWED pool;
  struct node *WEAVEC_BORROWED at;
};
struct slots {
  struct node *WEAVEC_OWNED *WEAVEC_BORROWED at;
};
struct reader reader_new(struct pool *p WEAVEC_LIFETIMEBOUND);
struct slots slots_new(struct pool *p WEAVEC_LIFETIMEBOUND);
int read_on(struct pool *p) {
  struct reader r = reader_new(p);
  node_new(p, 1);
  return r.at->op;
}
int slots(struct pool *p) {
  struct slots s = slots_new(p);
  node_new(p, 1);
  return *s.at != NULL; // expected-error {{'s.at' was taken from 'p' before the call to 'node_new'}}
}
// Through a pointer to a function.
struct hooks {
  struct node *(*make)(struct pool *WEAVEC_PRESERVES p WEAVEC_LIFETIMEBOUND, int op);
};
int hooked(const struct hooks *h, struct pool *p) {
  struct node *a = h->make(p, 1);
  struct node *b = h->make(p, 2);
  return a->op + b->op;
}
void hook(struct hooks *h) {
  h->make = node_new;
  h->make = node_any; // expected-error {{'node_any' does not say that it preserves what parameter 1 owns, and the type of the function pointer it is given to says otherwise}}
}

// Bodies.
static void grow(struct pool *p) {
  size_t room = p->room ? p->room * 2 : 8;
  struct node **bigger = realloc(p->nodes, room * sizeof *bigger);
  if (!bigger)
    abort();
  for (size_t i = p->room; i < room; i++)
    bigger[i] = NULL;
  p->nodes = bigger;
  p->room = room;
}
void pool_add(struct pool *p, struct node *n) {
  if (p->used == p->room)
    grow(p);
  p->nodes[p->used++] = n;
}
struct node *node_new(struct pool *p, int op) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->op = op;
  pool_add(p, n);
  return n;
}
char *pool_text(struct pool *p) {
  char *text = strdup(p->used ? "some" : "none");
  p->used += 0;
  return text;
}
void one_less(struct pool *WEAVEC_PRESERVES p) {
  if (p->used > 0)
    free(p->nodes[--p->used]); // expected-error {{'p' is WEAVEC_PRESERVES, and 'one_less' releases a 'struct node' that 'p' owns [weavec-safe:owner-path]}}
}
void renamed(struct pool *WEAVEC_PRESERVES p) {
  struct node *n = p->used > 0 ? p->nodes[0] : NULL;
  if (n) {
    free(n->name); // expected-error {{'p' is WEAVEC_PRESERVES, and 'renamed' releases a 'char' that 'p' may own}}
    n->name = NULL;
  }
}
void through(struct pool *WEAVEC_PRESERVES p) {
  one_less(p); // expected-error {{'p' is WEAVEC_PRESERVES, and 'through' releases a 'struct node' that 'p' owns}}
}
void unsaid(struct pool *WEAVEC_PRESERVES p) {
  node_any(p, 1); // expected-error {{'p' is WEAVEC_PRESERVES, and 'unsaid' calls 'node_any', which may release what 'p' owns}}
}
struct node *WEAVEC_OWNED taken(struct pool *WEAVEC_PRESERVES p) { // expected-error {{'p' is WEAVEC_PRESERVES, and 'taken' returns, as an owner, a block that 'p' may own}}
  if (p->used == 0)
    return NULL;
  struct node *n = p->nodes[--p->used];
  p->nodes[p->used] = NULL;
  return n;
}
static struct node *WEAVEC_OWNED spare;
void put_by(struct pool *WEAVEC_PRESERVES p) {
  if (!spare && p->used > 0) {
    spare = p->nodes[--p->used]; // expected-error {{'p' is WEAVEC_PRESERVES, and 'put_by' stores in 'spare' a block that 'p' may own}}
    p->nodes[p->used] = NULL;
  }
}
// What it makes itself, and what another argument owns, it may release.
void scratch(struct pool *WEAVEC_PRESERVES p, struct node *WEAVEC_OWNED other) {
  struct node *n = calloc(1, sizeof *n);
  free(n);
  if (other)
    free(other->name);
  free(other);
  node_new(p, 3);
}

// Where it may stand.
struct holder {
  struct pool *WEAVEC_PRESERVES p; // expected-error {{WEAVEC_PRESERVES is for a parameter}}
};
struct pool *WEAVEC_PRESERVES result(void); // expected-error {{WEAVEC_PRESERVES is for a parameter}}
void constant(const struct pool *WEAVEC_PRESERVES p); // expected-error {{WEAVEC_PRESERVES is on a pointer to 'const', through which nothing is released}}
void nothing(int *WEAVEC_PRESERVES p); // expected-error {{WEAVEC_PRESERVES is on a parameter that points to nothing that owns a block}}
void both(struct pool *WEAVEC_PRESERVES WEAVEC_DROPS p); // expected-error {{WEAVEC_PRESERVES is on a parameter whose block, or what it owns, the function takes}}
struct hidden;
void opaque(struct hidden *WEAVEC_PRESERVES p);
