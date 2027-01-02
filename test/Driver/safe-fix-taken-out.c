// Functions that take a node out of a list by its links back, or put
// another one in its place, and free it: the list owns the node, and their
// parameter is no owner (RFC 0061, amendment 94). The root is released
// where its own link is not known (RFC 0043, amendment 341).
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/taken-out.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/taken-out.c --check-prefix=TAKEN-OUT_C
// RUN: %weavec_cc -O1 -fno-weavec %t/taken-out.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/taken-out.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}2 4 6 / 6{{$}}
// OUT-NEXT: {{^}}20 4 60 / 60{{$}}
// OUT-NEXT: {{^}}20 4 / 4{{$}}
// TAKEN-OUT_C: struct node *WEAVEC_OWNED first, *last, *WEAVEC_OWNED next, *prev, *up;
// TAKEN-OUT_C: static void drop(struct node *n) {
// TAKEN-OUT_C: static void replace(struct node *old, struct node *WEAVEC_OWNED with) {
// TAKEN-OUT_C-NOT: root->first = NULL
//--- taken-out.c
#include <stdio.h>
#include <stdlib.h>

struct node { int k; struct node *first, *last, *next, *prev, *up; };
static void node_free(struct node *n) {
  if (!n)
    return;
  struct node *c = n->first;
  while (c) {
    struct node *next = c->next;
    node_free(c);
    c = next;
  }
  free(n);
}
static struct node *node_new(int k) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->k = k;
  return n;
}
static void append(struct node *up, struct node *n) {
  n->up = up;
  n->prev = up->last;
  if (up->last)
    up->last->next = n;
  else
    up->first = n;
  up->last = n;
}
static void drop(struct node *n) {
  struct node *up = n->up;
  if (n->prev)
    n->prev->next = n->next;
  else
    up->first = n->next;
  if (n->next)
    n->next->prev = n->prev;
  else
    up->last = n->prev;
  n->next = NULL;
  node_free(n);
}
static void replace(struct node *old, struct node *with) {
  struct node *up = old->up;
  with->up = up;
  with->prev = old->prev;
  with->next = old->next;
  if (old->prev)
    old->prev->next = with;
  else
    up->first = with;
  if (old->next)
    old->next->prev = with;
  else
    up->last = with;
  old->next = NULL;
  node_free(old);
}
static void show(const struct node *n) {
  for (const struct node *c = n->first; c; c = c->next)
    printf("%d ", c->k);
  printf("/ %d\n", n->last ? n->last->k : 0);
}
int main(void) {
  struct node *root = node_new(0);
  for (int i = 1; i <= 6; i++)
    append(root, node_new(i));
  for (struct node *c = root->first, *next; c; c = next) {
    next = c->next;
    if (c->k % 2)
      drop(c);
  }
  show(root);
  for (struct node *c = root->first, *next; c; c = next) {
    next = c->next;
    if (c->k != 4)
      replace(c, node_new(c->k * 10));
  }
  show(root);
  drop(root->last);
  show(root);
  node_free(root);
  return 0;
}
