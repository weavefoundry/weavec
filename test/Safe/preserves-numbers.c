// RFC 0066 amendment 3: a function of another file that is given only numbers
// has nothing of its caller's to release; and the error names the call inside
// the function that may.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <weavec.h>

#include <weavec/arena.h>
struct node {
  int v;
  struct node *WEAVEC_OWNED next;
};
struct pool {
  struct node *WEAVEC_OWNED first;
};
int hash(int);
int digits(const char *text, char separator);
void prune(struct pool *p);
static struct node *node_new(struct weavec_arena *a, int (*test)(int)) {
  struct node *n = weavec_arena_new(a, struct node);
  n->v = hash(1) + test(2) + digits("1,2", ',');
  return n;
}
struct node *parse(struct weavec_arena *WEAVEC_PRESERVES a WEAVEC_LIFETIMEBOUND,
                   int (*test)(int)) {
  return node_new(a, test);
}
static void inner(struct pool *p) {
  prune(p);
}
void outer(struct pool *WEAVEC_PRESERVES p) {
  inner(p); // expected-error {{'p' is WEAVEC_PRESERVES, and 'outer' calls 'inner', which may release what 'p' owns: it calls 'prune' [weavec-safe:owner-path]}}
}
void direct(struct pool *WEAVEC_PRESERVES p) {
  prune(p); // expected-error {{'p' is WEAVEC_PRESERVES, and 'direct' calls 'prune', which may release what 'p' owns [weavec-safe:owner-path]}}
}
