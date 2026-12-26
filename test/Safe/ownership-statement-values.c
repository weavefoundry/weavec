// RFC 0043 amendment 146: the value of a statement expression, which a local of
// its own names, is what that local was: a borrow, or an owner.
// RUN: %weavec_cc -fweavec-safe -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct node {
  int op;
  struct node *next;
};
struct pool {
  struct node *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(room) nodes;
  size_t used, room;
};
struct node *node_new(struct pool *WEAVEC_PRESERVES p WEAVEC_LIFETIMEBOUND, int op);
void pool_clear(struct pool *WEAVEC_DROPS p);
#define NODE(p, op)                                                            \
  ({                                                                           \
    struct pool *p_ = (p);                                                     \
    struct node *n_ = node_new(p_, op);                                        \
    n_;                                                                        \
  })
#define MAKE(type)                                                             \
  ({                                                                           \
    type *made_ = calloc(1, sizeof(type));                                     \
    if (!made_)                                                                \
      abort();                                                                 \
    made_;                                                                     \
  })

int declared(struct pool *p) {
  struct node *n = NODE(p, 1);
  pool_clear(p);
  return n->op; // expected-error {{'n' was taken from 'p' before the call to 'pool_clear'}}
}
int assigned(struct pool *p) {
  struct node *n;
  n = NODE(p, 1);
  pool_clear(p);
  return n->op; // expected-error {{'n' was taken from 'p' before the call to 'pool_clear'}}
}
int inside(struct pool *p) {
  struct node *n = ({
    struct node *all = node_new(p, 1);
    &all[0];
  });
  pool_clear(p);
  return n->op; // expected-error {{'n' was taken from 'p' before the call to 'pool_clear'}}
}
int kept(struct pool *p) {
  struct node *n = NODE(p, 1);
  struct node *m = NODE(p, 2);
  n->next = m;
  return n->op + m->op;
}
struct node *WEAVEC_OWNED made(void) {
  struct node *n = MAKE(struct node);
  n->next = NULL;
  return n;
}
struct node *WEAVEC_OWNED returned(void) { return MAKE(struct node); }
void released(int times) {
  for (int i = 0; i < times; i++) {
    struct node *n = MAKE(struct node);
    free(n);
  }
}
void stored(struct pool *p) {
  if (p->used < p->room) {
    free(p->nodes[p->used]);
    p->nodes[p->used++] = MAKE(struct node);
  }
}
void lost(void) {
  struct node *n = MAKE(struct node); // expected-error {{'made_' goes out of scope while it may still own its block}}
  n->op = 1;
}
int unused(void) {
  int op = ({
    struct node *n = calloc(1, sizeof *n);
    n ? n->op : 0;
  }); // expected-error {{'n' goes out of scope while it may still own its block}}
  return op;
}
