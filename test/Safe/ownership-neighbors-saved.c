// RFC 0043, amendment 317: rotations and moves with each neighbor in a local,
// whose statements come in any order: what a local was read from below a node
// is not the node, and what one member owns is not what another one does. At
// the end, what was released with the node.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct T {
  struct T *WEAVEC_OWNED left;
  struct T *WEAVEC_OWNED right;
  struct T *up;
  int k;
} T;
typedef struct R {
  T *WEAVEC_OWNED root;
  int n;
} R;
typedef struct S {
  struct S *WEAVEC_OWNED next;
  int v;
} S;
typedef struct Q {
  S *WEAVEC_OWNED head;
  S *tail;
  int n;
} Q;
// The link of the parent first.
void left_top_first(R *t, T *WEAVEC_ESCAPES x) {
  T *y = x->right, *b = y->left, *p = x->up;
  if (!p)
    t->root = y;
  else if (p->left == x)
    p->left = y;
  else
    p->right = y;
  x->right = b;
  y->up = p;
  if (b)
    b->up = x;
  y->left = x;
  x->up = y;
}
void left_top_last(R *t, T *WEAVEC_ESCAPES x) {
  T *y = x->right, *b = y->left, *p = x->up;
  x->right = b;
  if (b)
    b->up = x;
  y->up = p;
  if (!p)
    t->root = y;
  else if (p->left == x)
    p->left = y;
  else
    p->right = y;
  y->left = x;
  x->up = y;
}
// To the front, with every neighbor in a local.
void to_front(Q *l, int v) {
  S *at = l->head, *p = NULL;
  while (at && at->v != v) {
    p = at;
    at = at->next;
  }
  if (!at || !p)
    return;
  S *next = at->next, *first = l->head;
  p->next = next;
  at->next = first;
  l->head = at;
  if (!next)
    l->tail = p;
}
// The link of the node is cleared first.
void cut(Q *l, int v) {
  S *at = l->head, *p = NULL;
  while (at && at->v != v) {
    p = at;
    at = at->next;
  }
  if (!at)
    return;
  S *next = at->next;
  at->next = NULL;
  if (p)
    p->next = next;
  else
    l->head = next;
  if (l->tail == at)
    l->tail = p;
  l->n--;
  free(at);
}
void drop(T *WEAVEC_OWNED t) {
  if (!t)
    return;
  drop(t->left);
  drop(t->right);
  free(t);
}
int bad_below(R *t, T *x) {
  T *y = x->right, *b = y->left, *p = x->up;
  if (!p)
    t->root = NULL;
  else if (p->left == x)
    p->left = NULL;
  else
    p->right = NULL;
  drop(x);
// expected-error@+1 {{'b' points into what 'x' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  return b->k;
}
int bad_below2(R *t, T *x) {
  T *y = x->right, *p = x->up;
  if (!p)
    t->root = NULL;
  else if (p->left == x)
    p->left = NULL;
  else
    p->right = NULL;
  drop(x);
// expected-error@+1 {{'y' points into what 'x' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  return y->k;
}
void bad_below3(R *t, T *WEAVEC_ESCAPES x) {
  T *y = x->right, *b = y->left, *p = x->up;
  if (!p)
    t->root = y;
  else if (p->left == x)
    p->left = y;
  else
    p->right = y;
  x->right = NULL;
  drop(y->left);
  y->left = x;
// expected-error@+1 {{'b' points into what 'y->left' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  x->k = b->k;
}
void bad_twice(R *t, T *WEAVEC_ESCAPES x) {
  T *y = x->right, *b = y->left, *p = x->up;
  if (!p)
    t->root = y;
  else if (p->left == x)
    p->left = y;
  else
    p->right = y;
// expected-error@+1 {{'x->right' is an owner and 'b' is a borrow, not an owner [weavec-safe:owner-source]}}
  x->right = b;
  y->up = p;
  y->k++;
// expected-error@+1 {{returning while 'x' may still own its block [weavec-safe:owner-leak]}}
}
int bad_first(Q *l, int v) {
  S *at = l->head, *p = NULL;
  while (at && at->v != v) {
    p = at;
    at = at->next;
  }
  if (!at || !p)
    return 0;
  S *next = at->next, *first = l->head;
  p->next = next;
// expected-error@+1 {{'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  l->head = NULL;
  free(at);
// expected-error@+1 {{'first' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
  return first->v;
}
