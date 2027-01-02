// A node goes into a list through a pointer to the link before it: nothing
// between the move out of that link and the assignment to it can read it (RFC
// 0043, amendment 258).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct node {
  char *WEAVEC_OWNED name;
  struct node *parent;
  struct node *WEAVEC_OWNED child;
  struct node *WEAVEC_OWNED sibling;
  int k;
} node;
static void a1(node *WEAVEC_ESCAPES dir, node *WEAVEC_OWNED n) {
  node **at = &dir->child;
  while (*at && strcmp((*at)->name, n->name) < 0)
    at = &(*at)->sibling;
  n->sibling = *at;
  n->parent = dir;
  *at = n;
}
static void a2(node *WEAVEC_ESCAPES dir, node *WEAVEC_OWNED n) {
  node **at = &dir->child;
  while (*at && strcmp((*at)->name, n->name) < 0)
    at = &(*at)->sibling;
  n->parent = dir;
  n->sibling = *at;
  *at = n;
}
static void a3(node *dir, node *WEAVEC_OWNED n) {
  node **at = &dir->child;
  while (*at && strcmp((*at)->name, n->name) < 0)
    at = &(*at)->sibling;
  n->sibling = *at;
  n->k = dir->k;
  *at = n;
}
static void a4(node *WEAVEC_ESCAPES dir, node *WEAVEC_OWNED n) {
  n->sibling = dir->child;
  n->parent = dir;
  dir->child = n;
}
static void a5(node *dir, node *WEAVEC_OWNED n) {
  node **at = &dir->child;
  while (*at && strcmp((*at)->name, n->name) < 0)
    at = &(*at)->sibling;
  n->sibling = *at;
  dir->k++;
  *at = n;
}
typedef struct box {
  node *WEAVEC_OWNED head;
  char *WEAVEC_OWNED t;
  int n;
} box;
static void b1(node *dir, node *WEAVEC_OWNED n) {
  node **at = &dir->child;
  while (*at && (*at)->k < n->k)
    at = &(*at)->sibling;
// expected-error@+1 {{'*at' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  n->sibling = *at;
  at = &dir->child;
// expected-error@+1 {{'dir->child' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  *at = n;
}
static void b2(node *dir, node *WEAVEC_OWNED n) {
  node **at = &dir->child;
  while (*at && (*at)->k < n->k)
    at = &(*at)->sibling;
// expected-error@+1 {{'*at' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  n->sibling = *at;
  if (dir->child)
    dir->child->k = 1;
  *at = n;
}
static void b3(node *dir, node *WEAVEC_OWNED n) {
  node **at = &dir->child;
  while (*at && (*at)->k < n->k)
    at = &(*at)->sibling;
// expected-error@+1 {{'*at' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  n->sibling = *at;
  node *q = dir->child;
  dir->k = q ? q->k : 0;
  *at = n;
}
static void b4(node *dir, node *WEAVEC_OWNED n) {
  node **at = &dir->child;
  while (*at && (*at)->k < n->k)
    at = &(*at)->sibling;
  n->sibling = *at;
  free(n->name);
  n->name = NULL;
  *at = n;
}
static void b5(node *dir, node *WEAVEC_OWNED n) {
  node **at = &dir->child;
  while (*at && (*at)->k < n->k)
    at = &(*at)->sibling;
// expected-error@+1 {{'*at' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  n->sibling = *at;
  if (dir->k)
// expected-error@+1 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
    return;
  *at = n;
}
static void drop_list(node *WEAVEC_OWNED n) {
  while (n) {
    node *s = n->sibling;
    free(n->name);
    drop_list(n->child);
    free(n);
    n = s;
  }
}
static void b6(node *dir, node *WEAVEC_OWNED n) {
  node **at = &dir->child;
  while (*at && (*at)->k < n->k)
    at = &(*at)->sibling;
// expected-error@+1 {{'*at' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  n->sibling = *at;
  drop_list(dir->child);
// expected-error@+1 {{'at' points into what 'dir->child' owned before it was moved to 'drop_list' [weavec-safe:stale-borrow]}}
  *at = n;
// expected-error@+1 {{'dir->child' is left moved when 'b6' returns [weavec-safe:owner-moved]}}
}
static void b7(node *dir, node *WEAVEC_OWNED n) {
  node **at = &dir->child;
  while (*at && (*at)->k < n->k)
    at = &(*at)->sibling;
// expected-error@+1 {{'*at' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  n->sibling = *at;
  node **z = &dir->child;
  if (*z)
    (*z)->k = 1;
  *at = n;
}
static void b8(node *dir, node *WEAVEC_OWNED n, box *b) {
  node **at = &dir->child;
  while (*at && (*at)->k < n->k)
    at = &(*at)->sibling;
  n->sibling = *at;
  b->n++;
  b->t[0] = 'x';
  *at = n;
}
static int cnt;
static void bump(node *d) { cnt = d->child ? d->child->k : 0; }
static void c1(node *dir, node *WEAVEC_OWNED n) {
  node **at = &dir->child;
  while (*at && (*at)->k < n->k)
    at = &(*at)->sibling;
// expected-error@+1 {{'*at' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  n->sibling = *at;
  bump(dir);
  *at = n;
}
static void c2(node *dir, node *WEAVEC_OWNED n) {
  node **at = &dir->child;
  while (*at && (*at)->k < n->k)
    at = &(*at)->sibling;
  n->sibling = *at;
  cnt++;
  *at = n;
}
static void c3(node *dir, node *WEAVEC_OWNED n) {
  node **at = &dir->child;
  while (*at && (*at)->k < n->k)
    at = &(*at)->sibling;
// expected-error@+1 {{'*at' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  n->sibling = *at;
  node tmp = *dir;
  *at = n;
  cnt += tmp.k;
// expected-error@+6 {{'tmp.name' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
// expected-error@+5 {{'tmp.child' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
// expected-error@+4 {{'tmp.sibling' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
// expected-error@+3 {{'dir->name' is left moved when 'c3' returns [weavec-safe:owner-moved]}}
// expected-error@+2 {{'dir->child' is left moved when 'c3' returns [weavec-safe:owner-moved]}}
// expected-error@+1 {{'dir->sibling' is left moved when 'c3' returns [weavec-safe:owner-moved]}}
}
