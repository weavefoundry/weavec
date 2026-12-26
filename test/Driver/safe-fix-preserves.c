// RFC 0066 §4: a pointer into what a call's argument owns is used after the
// call, of a function that another file defines. That file shows that the
// function releases nothing of it, and 'weavec fix' writes so in the header.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . -- -std=gnu11 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=POOL < %t/pool.h
// RUN: cd %t && not env WEAVEC_CACHE_DIR=%t/cache %weavec check . -- -std=gnu11 | FileCheck %s --check-prefix=CHECK --implicit-check-not=error:
// FIX: 2 errors before, 1 after
// POOL: struct node *node_new(struct pool *WEAVEC_PRESERVES p WEAVEC_LIFETIMEBOUND, int op);
// POOL: void node_drop(struct pool *p);
// CHECK: use.c:{{[0-9]+}}:{{[0-9]+}}: error: 'a' was taken from 'p' before the call to 'node_drop'
//--- pool.h
#ifndef POOL_H
#define POOL_H
#include <stddef.h>
#include <weavec.h>
struct node {
  int op;
  struct node *left;
};
struct pool {
  struct node *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(room) nodes;
  size_t used, room;
};
struct node *node_new(struct pool *p WEAVEC_LIFETIMEBOUND, int op);
void node_drop(struct pool *p);
#endif
//--- pool.c
#include "pool.h"
#include <stdlib.h>
WEAVEC_SAFE_FILE
struct node *node_new(struct pool *p, int op) {
  if (p->used == p->room) {
    size_t room = p->room ? p->room * 2 : 8;
    struct node **bigger = realloc(p->nodes, room * sizeof *bigger);
    if (!bigger)
      abort();
    for (size_t i = p->room; i < room; i++)
      bigger[i] = NULL;
    p->nodes = bigger;
    p->room = room;
  }
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->op = op;
  p->nodes[p->used++] = n;
  return n;
}
void node_drop(struct pool *p) {
  if (p->used > 0) {
    free(p->nodes[--p->used]);
    p->nodes[p->used] = NULL;
  }
}
//--- use.c
#include "pool.h"
WEAVEC_SAFE_FILE
int kept(struct pool *p) {
  struct node *a = node_new(p, 1);
  struct node *b = node_new(p, 2);
  a->left = b;
  return a->op + b->op;
}
int dropped(struct pool *p) {
  struct node *a = node_new(p, 1);
  node_drop(p);
  return a->op;
}
