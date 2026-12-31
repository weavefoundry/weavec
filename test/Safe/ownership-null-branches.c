// What the branch of a test leaves where the local that it tests is not null
// (RFC 0043, amendment 296).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

typedef struct Tree {
  int v;
  char *WEAVEC_OWNED s;
  struct Tree *WEAVEC_OWNED l, *WEAVEC_OWNED r;
  struct Tree *p;
} Tree;
typedef struct Node {
  int v;
  struct Node *WEAVEC_OWNED next;
} Node;

void use(const Node *n);
void clear(Tree *WEAVEC_OWNED t) {
  if (t) {
    clear(t->l);
    clear(t->r);
    free(t->s);
    free(t);
  }
}

// The branch where the local is not null stores the block elsewhere.
void stored(Tree * WEAVEC_OWNED * root, Tree *x) {
  Tree *a = x->l;
  if (a)
    *root = a;
  x->l = NULL;
  if (!a)
    return;
// expected-error@+1 {{'a->s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(a->s);
// expected-error@+1 {{'a->l' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  clear(a->l);
// expected-error@+1 {{'a->r' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  clear(a->r);
// expected-error@+1 {{'a' is given up again after it was moved into '*root' [weavec-safe:owner-moved]}}
  free(a);
}
void stored_in_member(Tree *y, Tree *x) {
  Tree *a = x->l;
  if (a)
    y->r = a;
  x->l = NULL;
// expected-error@+1 {{'a' is given up again after it was moved into 'y->r' [weavec-safe:owner-moved]}}
  free(a);
}
void stored_and_cleared(Tree *y, Tree *x) {
  Tree *a = x->l;
  if (a) {
    y->r = a;
    x->l = NULL;
  }
// expected-error@+1 {{'a' is given up while 'x->l' still owns its block [weavec-safe:owner-moved]}}
  free(a);
}
// One place has it at the end.
void moved(Tree *y, Tree *x) {
  Tree *a;
  clear(y->r);
  y->r = NULL;
  a = x->l;
  if (a)
    y->r = a;
  x->l = NULL;
}

// What is left where the walk ended at the last node.
Node *WEAVEC_OWNED cut(Node *WEAVEC_OWNED a) {
  Node *m = a, *n;
  if (!a)
    return NULL;
  while (m->next && m->next->v)
    m = m->next;
  n = m->next;
  m->next = NULL;
  if (!n)
// expected-error@+1 {{returning while 'a' may still own its block [weavec-safe:owner-leak]}}
    return NULL;
  use(a);
// expected-error@+1 {{returning while 'a' may still own its block [weavec-safe:owner-leak]}}
  return n;
}
Node *WEAVEC_OWNED cut_right(Node *a) {
  Node *m = a, *n;
  while (m->next && m->next->v)
    m = m->next;
  n = m->next;
  m->next = NULL;
  if (!n)
    return NULL;
  use(a);
  return n;
}
