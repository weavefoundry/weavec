// RFC 0043 amendment 205: a local that takes the link out of a node which then
// has none (Rust's take()) owns the rest of the list until it is given on.

// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct node { struct node *WEAVEC_OWNED next; struct node *prev; int v; };
struct list { struct node *WEAVEC_OWNED head; struct node *WEAVEC_OWNED other; struct node *tail; };
static void take(struct list *l, struct node *n) {
  struct node *next = n->next;
  n->next = NULL;
  if (next) next->prev = n->prev; else l->tail = n->prev;
  if (n->prev) n->prev->next = next; else l->head = next;
  n->prev = NULL;
}
static void a(struct list *l, struct node *n) {
  struct node *next = n->next;
  n->next = NULL;
  if (n->prev) n->prev->next = next; else l->head = next;
// expected-error@+1 {{'l->other->next' may still own its block when 'l->other' is released [weavec-safe:owner-leak]}}
  free(l->other);
// expected-error@+1 {{'next' is given up again after it was moved into 'l->head' [weavec-safe:owner-moved]}}
  l->other = next;
}
static void b(struct list *l, struct node *n) {
  struct node *next = n->next;
  n->next = NULL;
  l->tail = n->prev;
// expected-error@+1 {{'next->next' may still own its block when 'next' is released [weavec-safe:owner-leak]}}
  free(next);
// expected-error@+2 {{'next' is used after it was released by 'free' [weavec-safe:owner-moved]}}
// expected-error@+1 {{'next' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  if (n->prev) n->prev->next = next; else l->head = next;
}
static void c(struct list *l, struct node *n) {
  struct node *next = n->next;
  if (n->prev) n->prev->next = next; else l->head = next;
  n->next = NULL;
// expected-error@+1 {{'next' is given up again after it was moved into 'l->head' [weavec-safe:owner-moved]}}
  free(next);
}
static void d(struct list *l, struct node *n, int k) {
  struct node *next = n->next;
  if (k) n->next = NULL;
// expected-error@+2 {{'next' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
// expected-error@+1 {{'next' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  if (n->prev) n->prev->next = next; else l->head = next;
}
static void e(struct list *l, struct node *n) {
  struct node *next = n->next;
  n->next = NULL;
  if (n->prev) n->prev->next = next;
// expected-error@+2 {{'next' goes out of scope while it may still own its block, when 'n->prev' is null [weavec-safe:owner-leak]}}
// expected-error@+1 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
}
