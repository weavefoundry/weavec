// The declarations whose pointer a typedef or a macro has: an annotation goes
// after its name (RFC 0061, amendments 87 and 88).
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdlib.h>
#include <weavec.h>

typedef struct node *NodeRef;
#define NODE struct node *
#define ARGS(x) x
#define VEC(T, name) T *name
struct node {
  int value;
};

// CHECK: fix (certain): declare it 'NodeRef WEAVEC_OWNED n'
void drop(NodeRef n) { free(n); }

// CHECK: fix (certain): declare it 'NODE WEAVEC_OWNED n'
void drop_macro(NODE n) { free(n); }

// (The argument of a macro is written where it is.)
// CHECK: fix (certain): declare it 'struct node *WEAVEC_OWNED n'
void drop_old ARGS((struct node *n));
void drop_old(struct node *n) { free(n); }

// CHECK: fix (likely): declare it 'NodeRef WEAVEC_OWNED make'
NodeRef make(int value) {
  struct node *n = malloc(sizeof *n);
  if (n)
    n->value = value;
  return n;
}

// (One type for both names.)
struct pair {
  NodeRef first, second;
};
// CHECK: 'p->first' is released by 'free' and is not an owner
// CHECK-NOT: fix (
// CHECK: 4 of 5 errors carry a fix
void pair_end(struct pair *p) {
  free(p->first);
  p->first = NULL;
}
