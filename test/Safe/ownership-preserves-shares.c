// RFC 0066 amendment 10: a function that preserves what its parameter owns
// may release what it made, and give up a share of its own.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#include <weavec/arena.h>
struct blk {
  int n;
};
struct cnt {
  int WEAVEC_REFCOUNT count;
  int n;
};
struct blk *WEAVEC_OWNED mk(void);
void drop(struct blk *WEAVEC_OWNED v);
void dropb(char *WEAVEC_OWNED v);
struct cnt *WEAVEC_OWNED copy(struct cnt *v);
void cdrop(struct cnt *WEAVEC_OWNED v);
struct konst {
  struct konst *WEAVEC_OWNED next;
  struct blk *WEAVEC_OWNED value;
  struct cnt *WEAVEC_OWNED c;
};
struct tree {
  struct weavec_arena arena;
  struct konst *WEAVEC_OWNED consts;
};
struct node {
  struct node *next;
  struct konst *value;
};
struct node *node_new(struct tree *WEAVEC_PRESERVES t WEAVEC_LIFETIMEBOUND) {
  return weavec_arena_new(&t->arena, struct node);
}
struct node *a(struct tree *WEAVEC_PRESERVES t WEAVEC_LIFETIMEBOUND) {
  drop(mk());
  return node_new(t);
}
struct node *b(struct tree *WEAVEC_PRESERVES t WEAVEC_LIFETIMEBOUND,
               struct cnt *v) {
  cdrop(copy(v));
  return node_new(t);
}
struct node *c(struct tree *WEAVEC_PRESERVES t WEAVEC_LIFETIMEBOUND,
               char *WEAVEC_OWNED v) {
  dropb(v);
  return node_new(t);
}
struct node *d(struct tree *WEAVEC_PRESERVES t WEAVEC_LIFETIMEBOUND,
               struct cnt *v, int k) {
  struct cnt *x = copy(v);
  if (k)
    cdrop(x);
  else {
    struct blk *y = mk();
    drop(y);
    cdrop(x);
  }
  return node_new(t);
}
struct rec {
  int WEAVEC_REFCOUNT count;
  struct rec *WEAVEC_OWNED kid;
  struct blk *WEAVEC_OWNED b;
};
struct rec *WEAVEC_OWNED rcopy(struct rec *v);
struct rec *WEAVEC_OWNED rcopyp(struct rec *WEAVEC_PRESERVES v);
void rdrop(struct rec *WEAVEC_OWNED v);
struct rtree {
  struct rec *WEAVEC_OWNED top;
};
// expected-error@+1 {{'t' is WEAVEC_PRESERVES, and 'e' calls 'rdrop', which may release what 't' owns [weavec-safe:owner-path]}}
void e(struct rtree *WEAVEC_PRESERVES t, struct rec *v) { rdrop(rcopy(v)); }
void f(struct rtree *WEAVEC_PRESERVES t, struct rec *v) { rdrop(rcopyp(v)); }
void g(struct rtree *WEAVEC_PRESERVES t, struct rec *v) {
  struct rec *x = rcopyp(v);
// expected-error@+1 {{'t' is WEAVEC_PRESERVES, and 'g' calls 'drop', which may release what 't' owns [weavec-safe:owner-path]}}
  drop(x->b);
  x->b = NULL;
  rdrop(x);
}
void h(struct rtree *WEAVEC_PRESERVES t, struct rec *v) {
  struct rec *x = rcopyp(v);
// expected-error@+1 {{'t' is WEAVEC_PRESERVES, and 'h' calls 'rdrop', which may release what 't' owns [weavec-safe:owner-path]}}
  rdrop(x->kid);
  x->kid = NULL;
  rdrop(x);
}
