// RFC 0043, amendment 298: what a function does with what another one
// returned.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct list;
struct node {
  struct node *WEAVEC_OWNED next;
  struct list *list;
  int v;
};
struct list {
  struct node *WEAVEC_OWNED head;
  struct node *WEAVEC_OWNED spare;
};
static struct node *WEAVEC_OWNED detach(struct node *n) {
  struct node **at = &n->list->head;
  while (*at != n)
    at = &(*at)->next;
  *at = n->next;
  n->next = NULL;
  return n;
}
static void finish(struct node *n) {
  struct node *own = detach(n);
  free(own);
}
void f1(void *ctx) {
  struct node *n = ctx;
  finish(n);
}
void f2(void *ctx) {
  struct node *n = ctx;
  finish(n);
// expected-error@+2 {{'n' is used after it was released by 'finish' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'n' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
  free(n);
}
void f3(void *ctx) {
  struct node *n = ctx;
  finish(n);
// expected-error@+1 {{'n' is used after it was released by 'finish' [weavec-safe:stale-borrow]}}
  n->v = 1;
}
static void park(struct list *l, struct node *n) {
  struct node *own = detach(n);
  if (l->spare) {
    free(own);
    return;
  }
  l->spare = own;
}
void f4(struct list *l, void *ctx) {
  struct node *n = ctx;
  park(l, n);
}
void f5(struct list *l, void *ctx) {
  struct node *n = ctx;
  park(l, n);
// expected-error@+2 {{'n' is used after it was released by 'park' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'n' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
  free(n);
}
static struct node *WEAVEC_OWNED again(struct node *n) { return detach(n); }
void f6(void *ctx) {
  struct node *n = ctx;
  struct node *m = again(n);
  free(m);
}
void f7(void *ctx) {
  struct node *n = ctx;
  again(n);
  free(n);
}
void f8(void *ctx) {
  struct node *n = ctx;
  struct node *m = again(n);
  free(m);
// expected-error@+2 {{'n' points into what 'm' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'n' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
  free(n);
}
static struct node *WEAVEC_OWNED named(struct node *n) {
  struct node *own = detach(n);
  own->v = 2;
  return own;
}
void f9(void *ctx) {
  struct node *n = ctx;
  struct node *m = named(n);
  free(m);
}
void g1(void *ctx) {
  struct node *n = ctx;
  named(n);
  free(n);
}
static struct node *WEAVEC_OWNED perhaps(struct node *n, bool b) {
  if (!b)
    return NULL;
  return detach(n);
}
void g2(void *ctx, bool b) {
  struct node *n = ctx;
  struct node *m = perhaps(n, b);
  free(m);
}
void g3(void *ctx, bool b) {
  struct node *n = ctx;
// expected-error@+1 {{the result of 'perhaps' owns a block and is not kept in an owner [weavec-safe:owner-leak]}}
  perhaps(n, b);
// expected-error@+1 {{'n' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
  free(n);
}
void g4(void *ctx, bool b) {
  struct node *n = ctx;
// expected-error@+1 {{the result of 'perhaps' owns a block and is not kept in an owner [weavec-safe:owner-leak]}}
  perhaps(n, b);
}
static struct node *WEAVEC_OWNED other(struct node *n) {
  struct node *own = detach(n);
  free(own);
  return calloc(1, sizeof(struct node));
}
void g5(void *ctx) {
  struct node *n = ctx;
  struct node *m = other(n);
  free(m);
}
void g6(void *ctx) {
  struct node *n = ctx;
  struct node *m = other(n);
  free(m);
// expected-error@+2 {{'n' is used after it was released by 'other' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'n' is released by 'free' and is not an owner [weavec-safe:owner-source]}}
  free(n);
}
static void leave(struct node *n) { detach(n); }
void g7(void *ctx) {
  struct node *n = ctx;
  leave(n);
  free(n);
}
void g8(void *ctx) {
  struct node *n = ctx;
  leave(n);
// expected-error@+1 {{'n' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
