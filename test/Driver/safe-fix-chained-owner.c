// RFC 0061 amendment 98: 'w->focus = w->root = leaf(v);' gives two places
// one block. The one that is moved along the tree afterwards only refers to
// it, and the other owns it.
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/windows.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/windows.c --check-prefix=WINDOWS_C
// RUN: %weavec_cc -O1 -fno-weavec %t/windows.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/windows.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}1 4{{$}}
// WINDOWS_C: struct node *focus, *WEAVEC_OWNED root;
//--- windows.c
#include <stdio.h>
#include <stdlib.h>
struct node { struct node *parent, *first, *second; int v; };
struct window { struct node *focus, *root; };
static struct node *leaf(int v) {
  struct node *n = calloc(1, sizeof *n);
  if (!n) abort();
  n->v = v;
  return n;
}
static void node_free(struct node *n) {
  if (!n) return;
  node_free(n->first);
  node_free(n->second);
  free(n);
}
static struct node *split(struct node *n, int v) {
  n->first = leaf(n->v);
  n->second = leaf(v);
  n->first->parent = n->second->parent = n;
  return n->second;
}
static struct node *leftmost(struct node *n) {
  while (n->first) n = n->first;
  return n;
}
static struct node *next_leaf(struct node *n) {
  while (n->parent && n->parent->second == n) n = n->parent;
  return leftmost(n->parent ? n->parent->second : n);
}
struct window *window_new(int v) {
  struct window *w = calloc(1, sizeof *w);
  if (!w) abort();
  w->focus = w->root = leaf(v);
  return w;
}
void window_split(struct window *w, int v) { w->focus = split(w->focus, v); }
void window_next(struct window *w) { w->focus = next_leaf(w->focus); }
void window_free(struct window *w) { node_free(w->root); free(w); }
struct window *window_wide(int v) {
  struct window *w = calloc(1, sizeof *w);
  if (!w) abort();
  w->root = w->focus = leaf(v);
  return w;
}
int main(void) {
  struct window *w = window_new(1), *v = window_wide(4);
  window_split(w, 2);
  window_split(w, 3);
  window_next(w);
  printf("%d %d\n", w->focus->v, v->focus->v);
  window_free(w);
  window_free(v);
  return 0;
}
