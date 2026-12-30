// RFC 0043 amendment 237: an owner is replaced by one out of the array that
// its own block owns ('e->child = only->child;'), and the rest of the block
// is then released. (m9 releases the array without 'label', which is not
// said: one element was released, and the rules do not count them.)
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct rnode;
typedef struct edge {
  char *WEAVEC_OWNED label;
  struct rnode *WEAVEC_OWNED child;
} edge;
typedef struct rnode {
  edge *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) edges;
  int n, cap;
  int v;
} rnode;
void m1(edge *e) {
  rnode *n = e->child;
  if (!n || n->n != 1)
    return;
  edge *only = &n->edges[0];
  e->child = only->child;
  free(only->label);
  free(n->edges);
  free(n);
}
void m2(edge *e) {
  rnode *n = e->child;
  if (!n || n->n != 1)
    return;
  e->child = n->edges[0].child;
  free(n->edges[0].label);
  free(n->edges);
  free(n);
}
void m3(edge *e) {
  rnode *n = e->child;
  if (!n || n->n != 1)
    return;
  rnode *c = n->edges[0].child;
  free(n->edges[0].label);
  free(n->edges);
  free(n);
  e->child = c;
}
void m4(edge *e) {
  rnode *n = e->child;
  if (!n || n->n != 1)
    return;
  edge only = n->edges[0];
  free(only.label);
  free(n->edges);
  free(n);
  e->child = only.child;
}
void m5(edge *e) {
  rnode *n = e->child;
  if (!n || n->n != 1)
    return;
  edge only = n->edges[0];
  e->child = only.child;
  free(only.label);
  free(n->edges);
  free(n);
}
struct ln {
  struct ln *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
};
void k1(struct ln *l) {
  struct ln *n = l->next;
  if (!n)
    return;
  l->next = n->next;
  free(n->name);
  free(n);
}
struct bx {
  struct in {
    struct ln *WEAVEC_OWNED c;
    char *WEAVEC_OWNED s;
  } *WEAVEC_OWNED in;
};
void m6(edge *e) {
  rnode *n = e->child;
  if (!n || n->n != 1)
    return;
  edge *only = &n->edges[0];
// expected-error@+2 {{'only->child' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'e->child' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  e->child = only->child;
// expected-error@+1 {{'only' points into what 'e->child' owned before it was replaced [weavec-safe:stale-borrow]}}
  free(only->child);
// expected-error@+1 {{'n' points into what 'e->child' owned before it was replaced [weavec-safe:stale-borrow]}}
  free(n->edges);
// expected-error@+1 {{'n' is given up while 'e->child' still owns its block [weavec-safe:owner-moved]}}
  free(n);
}
void m7(edge *e) {
  rnode *n = e->child;
  if (!n || n->n != 1)
    return;
  edge *only = &n->edges[0];
// expected-error@+2 {{'only->child' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'e->child' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  e->child = only->child;
// expected-error@+1 {{'only' points into what 'e->child' owned before it was replaced [weavec-safe:stale-borrow]}}
  free(only->label);
// expected-error@+1 {{'n' points into what 'e->child' owned before it was replaced [weavec-safe:stale-borrow]}}
  free(n->edges[0].child);
  free(n->edges);
// expected-error@+1 {{'n' is given up while 'e->child' still owns its block [weavec-safe:owner-moved]}}
  free(n);
}
void m8(edge *e) {
  rnode *n = e->child;
  if (!n || n->n != 1)
    return;
  edge *only = &n->edges[0];
  e->child = only->child;
  free(n->edges);
// expected-error@+1 {{'only' points into what 'n->edges' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  free(only->label);
  free(n);
}
void m9(edge *e) {
  rnode *n = e->child;
  if (!n || n->n != 1)
    return;
  edge *only = &n->edges[0];
  e->child = only->child;
  free(n->edges);
  free(n);
}
int m10(edge *e) {
  rnode *n = e->child;
  if (!n || n->n != 1)
    return 0;
  edge *only = &n->edges[0];
  e->child = only->child;
  free(only->label);
  free(n->edges);
  free(n);
// expected-error@+1 {{'only' points into what 'n->edges' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return only->label != NULL;
}
void m11(edge *e) {
  rnode *n = e->child;
  if (!n || n->n != 1)
    return;
  edge *only = &n->edges[0];
  e->child = only->child;
  free(only->label);
  free(n->edges);
  free(n);
  if (e->child)
    e->child->v++;
}
