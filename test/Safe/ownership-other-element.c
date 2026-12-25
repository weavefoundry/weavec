// RFC 0043 amendment 80: a borrow of one element of an array of owners stays
// as another one, whose index differs by a constant, is moved out or released.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe %s
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -fno-caret-diagnostics -DSAME %s 2>&1 | FileCheck %s --implicit-check-not=error:
#include <stdlib.h>
#include <weavec.h>

struct node {
  int n;
  int leaf;
  char *WEAVEC_OWNED keys[5];
  struct node *WEAVEC_OWNED kids[6];
};
struct vec {
  struct node * WEAVEC_OWNED * WEAVEC_COUNTED_BY(n) WEAVEC_OWNED p;
  int n;
};
void node_free(struct node *WEAVEC_OWNED x);
void rotate(struct node *x);
int compare(const void *a, const void *b);

#ifndef SAME

// Two neighbors: the right one goes, the left one stays.
void merge(struct node *x, int i) {
  struct node *left = x->kids[i];
  struct node *right = x->kids[i + 1];
  x->kids[i + 1] = NULL;
  left->n += right->n;
  node_free(right);
}

// What one of them owns goes to the other, whose own elements move first.
void borrow_from_left(struct node *x, int i) {
  struct node *c = x->kids[i], *l = x->kids[i - 1];
  for (int j = c->n; j >= 0; j--)
    c->kids[j + 1] = c->kids[j];
  c->kids[0] = l->kids[l->n];
  l->kids[l->n] = NULL;
  c->n++;
  l->n--;
}

// The keys of the parent move; its children do not.
void take_key(struct node *x, int i) {
  struct node *y = x->kids[i];
  struct node *z = x->kids[i + 1];
  for (int j = i; j + 1 < x->n; j++) {
    free(x->keys[j]);
    x->keys[j] = x->keys[j + 1];
    x->keys[j + 1] = NULL;
  }
  x->kids[i + 1] = NULL;
  y->n += z->n;
  node_free(z);
}

#else

// The same element.
void same(struct node *x, int i) {
  struct node *y = x->kids[i];
  node_free(x->kids[i]);
  x->kids[i] = NULL;
  // CHECK: :[[#@LINE+1]]:3: error: 'y' points into what 'x->kids[...]' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]
  y->n++;
}
// One that may be the same.
void maybe(struct node *x, int i, int j) {
  struct node *y = x->kids[i];
  node_free(x->kids[j]);
  x->kids[j] = NULL;
  // CHECK: :[[#@LINE+1]]:3: error: 'y' points into what 'x->kids[...]' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]
  y->n++;
}
// The index is another since.
void stepped(struct node *x, int i) {
  struct node *y = x->kids[i + 1];
  i++;
  node_free(x->kids[i]);
  x->kids[i] = NULL;
  // CHECK: :[[#@LINE+1]]:3: error: 'y' points into what 'x->kids[...]' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]
  y->n++;
}
// The index wraps, and is the same.
void wrapped(struct node *x, unsigned i) {
  struct node *y = x->kids[i];
  node_free(x->kids[i + 4294967295u + 1u]);
  x->kids[i + 4294967295u + 1u] = NULL;
  // CHECK: :[[#@LINE+1]]:3: error: 'y' points into what 'x->kids[...]' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]
  y->n++;
}
// A member says which one, and a call may change it.
void counted(struct node *x) {
  struct node *y = x->kids[x->n];
  x->n--;
  node_free(x->kids[x->n + 1]);
  x->kids[x->n + 1] = NULL;
  // CHECK: :[[#@LINE+1]]:3: error: 'y' points into what 'x->kids[...]' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]
  y->n++;
}
// The block moved to the other element first, by either name of the array.
void shifted(struct node *x, int i) {
  struct node *y = x->kids[i];
  x->kids[i + 1] = x->kids[i];
  x->kids[i] = NULL;
  node_free(x->kids[i + 1]);
  x->kids[i + 1] = NULL;
  // CHECK: :[[#@LINE+1]]:3: error: 'y' points into what 'x->kids[...]' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]
  y->n++;
}
void shifted_by_another_name(struct node *x, int i) {
  struct node *y = x->kids[i];
  struct node *w = x;
  w->kids[i + 1] = w->kids[i];
  w->kids[i] = NULL;
  node_free(x->kids[i + 1]);
  x->kids[i + 1] = NULL;
  // CHECK: :[[#@LINE+1]]:3: error: 'y' points into what 'x->kids[...]' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]
  y->n++;
}
// A call moved them.
void called(struct node *x, int i) {
  struct node *y = x->kids[i];
  rotate(x);
  node_free(x->kids[i + 1]);
  x->kids[i + 1] = NULL;
  // CHECK: :[[#@LINE+1]]:3: error: 'y' was taken from 'x' before the call to 'rotate', which may release or replace what 'x' owns [weavec-safe:stale-borrow]
  y->n++;
}
static void swap(struct node *x, int i) {
  struct node *WEAVEC_OWNED t = x->kids[i];
  x->kids[i] = x->kids[i + 1];
  x->kids[i + 1] = t;
}
void swapped(struct node *x, int i) {
  struct node *y = x->kids[i];
  swap(x, i);
  node_free(x->kids[i + 1]);
  x->kids[i + 1] = NULL;
  // CHECK: :[[#@LINE+1]]:3: error: 'y' was taken from 'x' before the call to 'swap', which may release or replace what 'x' owns [weavec-safe:stale-borrow]
  y->n++;
}
void sorted(struct vec *v) {
  struct node *y = v->p[0];
  qsort(v->p, (size_t)v->n, sizeof *v->p, compare);
  node_free(v->p[1]);
  v->p[1] = NULL;
  // CHECK: :[[#@LINE+1]]:3: error: 'y' points into what 'v->p[...]' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]
  y->n++;
}
// One block went below the other.
void below(struct node *x, int i) {
  struct node *y = x->kids[i];
  struct node *z = x->kids[i + 1];
  if (y->kids[0])
    abort();
  y->kids[0] = z;
  x->kids[i + 1] = NULL;
  node_free(y->kids[0]);
  y->kids[0] = NULL;
  // CHECK: :[[#@LINE+1]]:3: error: 'z' points into what 'y->kids[...]' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]
  z->n++;
}
// What the element's block owns goes with it.
void deep(struct node *x, int i) {
  struct node *y = x->kids[i];
  struct node *w = y->kids[0];
  node_free(x->kids[i]);
  x->kids[i] = NULL;
  // CHECK: :[[#@LINE+1]]:3: error: 'w' points into what 'x->kids[...]' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]
  w->n++;
}

#endif
