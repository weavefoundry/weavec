// RFC 0043 amendment 24: a local owner stored in a place is a borrow of it
// from then on.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -DRUN %s -o %t && %t
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  int v;
};
struct list {
  struct node *WEAVEC_OWNED head;
  struct node *tail;
  size_t n;
};
struct ints {
  int *WEAVEC_OWNED data;
  size_t len, cap;
};

static struct node *push(struct list *l, int v) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return NULL;
  n->next = l->head;
  l->head = n;
  n->v = v;
  if (!l->tail)
    l->tail = n;
  l->n++;
  return n;
}
static int grow(struct ints *s) {
  size_t cap = s->cap * 2 + 4;
  int *g = realloc(s->data, cap * sizeof *g);
  if (!g)
    return -1;
  s->data = g;
  s->cap = cap;
  g[s->len] = 7;
  g += s->len;
  *g += 1;
  s->len++;
  return 0;
}
static void bump(struct node *n) { n->v++; }
// The new root of a tree, given on to a function that changes what is below.
static void deepen(struct node *WEAVEC_OWNED *root, int v) {
  struct node *r = calloc(1, sizeof *r);
  if (!r)
    return;
  r->next = *root;
  *root = r;
  r->v = v;
  bump(r);
}
static void release(struct list *WEAVEC_DROPS l) {
  while (l->head) {
    struct node *WEAVEC_OWNED n = l->head;
    l->head = n->next;
    n->next = NULL;
    free(n);
  }
}
// Again and again, and borrowed from.
static int build(struct list *l) {
  for (int i = 0; i < 4; i++) {
    struct node *n = malloc(sizeof *n);
    if (!n)
      return -1;
    n->v = i;
    n->next = l->head;
    l->head = n;
    struct node *m = n;
    n->v += m->v;
  }
  return 0;
}

#ifndef RUN
void twice(struct list *l, struct list *m) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return;
  free(l->head); // expected-error {{'l->head->next' may still own its block}}
  l->head = n;
  free(m->head); // expected-error {{'m->head->next' may still own its block}}
  m->head = n; // expected-error {{'n' is given up again after it was moved into 'l->head' [weavec-safe:owner-moved]}}
}
void released(struct ints *s) {
  int *g = calloc(4, sizeof *g);
  free(s->data);
  s->data = g;
  free(g); // expected-error {{'g' is given up again after it was moved into 's->data' [weavec-safe:owner-moved]}}
}
int ended(struct ints *s) {
  int *g = calloc(4, sizeof *g);
  if (!g)
    return 0;
  free(s->data);
  s->data = g;
  free(s->data);
  s->data = NULL;
  return g[0]; // expected-error {{'g' points into what 's->data' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int either(struct ints *s, int keep) {
  int *g = calloc(4, sizeof *g);
  if (!g)
    return 0;
  if (keep) {
    free(s->data);
    s->data = g;
  } else {
    free(g);
  }
  return g[0]; // expected-error {{'g' is used after it was}}
}
int *WEAVEC_OWNED returned(struct ints *s) {
  int *g = calloc(4, sizeof *g);
  free(s->data);
  s->data = g;
  return g; // expected-error {{'g' is given up again after it was moved into 's->data' [weavec-safe:owner-moved]}}
}
#endif

int main(void) {
  struct list l = {0};
  struct node *first = push(&l, 1);
  struct node *second = push(&l, 2);
  int good = first && second && first->v == 1 && second->v == 2;
  struct node *WEAVEC_OWNED root = l.head;
  l.head = NULL;
  deepen(&root, 3);
  l.head = root;
  good = good && l.head->v == 4 && l.head->next->v == 2;
  good = good && build(&l) == 0 && l.head->v == 6;
  release(&l);
  struct ints s = {0};
  good = good && grow(&s) == 0 && s.data[0] == 8;
  free(s.data);
  return !good;
}
