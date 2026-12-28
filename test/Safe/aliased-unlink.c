// RFC 0068 amendment 7: a node is taken out of a list by the assignment of the
// link before it, and its own links are cleared at once afterwards: nothing in
// between releases, and nothing is called.

// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct WEAVEC_ALIASED node { struct node *WEAVEC_OWNED next; struct node *prev; int v; };
struct list { struct node *WEAVEC_OWNED head; struct node *tail; };
struct node *WEAVEC_OWNED detach(struct list *l, struct node *n) {
  if (n->prev) n->prev->next = n->next; else l->head = n->next;
  if (n->next) n->next->prev = n->prev; else l->tail = n->prev;
  n->next = n->prev = NULL;
  return n;
}
struct node *WEAVEC_OWNED braces(struct list *l, struct node *n) {
  if (n->prev) { n->prev->next = n->next; } else { l->head = n->next; }
  if (n->next) { n->next->prev = n->prev; } else { l->tail = n->prev; }
  n->next = NULL;
  n->prev = NULL;
  return n;
}
void log1(struct node *n);
struct node *WEAVEC_OWNED d1(struct list *l, struct node *n) {
// expected-error@+2 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  if (n->prev) n->prev->next = n->next; else l->head = n->next;
  log1(n->prev);
  n->next = n->prev = NULL;
  return n;
}
struct node *WEAVEC_OWNED d2(struct list *l, struct node *n, struct node *m) {
// expected-error@+2 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  if (n->prev) n->prev->next = n->next; else l->head = n->next;
  if (m->next) m->next->prev = NULL;
  n->next = n->prev = NULL;
  return n;
}
struct node *WEAVEC_OWNED d3(struct list *l, struct node *n, struct node *m) {
// expected-error@+2 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  if (n->prev) n->prev->next = n->next; else l->head = n->next;
// expected-error@+1 {{'n' is returned while 'n->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  if (l->tail == n) return n;
  n->next = n->prev = NULL;
  return n;
}
struct node *WEAVEC_OWNED d4(struct list *l, struct node *n, struct node *m) {
// expected-error@+2 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  if (n->prev) n->prev->next = n->next; else l->head = n->next;
// expected-error@+1 {{'m->next->next' may still own its block when 'm->next' is released [weavec-safe:owner-leak]}}
  free(m->next);
  m->next = NULL;
  n->next = n->prev = NULL;
  return n;
}
struct node *WEAVEC_OWNED d5(struct list *l, struct node *n) {
// expected-error@+2 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  if (n->prev) n->prev->next = n->next; else l->head = n->next;
  if (n->v) { n->next = NULL; }
// expected-error@+1 {{'n' is returned while 'n->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  return n;
}
struct WEAVEC_ALIASED conn { struct conn *WEAVEC_OWNED next; struct conn *prev; char *WEAVEC_OWNED name; };
struct table { struct conn *WEAVEC_OWNED head; };
// Amendment 8: or the node is released, by the library: nothing is left in it.
void drop(struct table *t, struct conn *n) {
  if (n->prev) n->prev->next = n->next; else t->head = n->next;
  if (n->next) n->next->prev = n->prev;
  free(n->name);
  free(n);
}
void drop_one(struct table *t, struct conn *n) {
  if (n->prev) n->prev->next = n->next; else t->head = n->next;
  if (n->next) n->next->prev = n->prev;
// expected-error@+1 {{'n->name' may still own its block when 'n' is released [weavec-safe:owner-leak]}}
  free(n);
}
void drop_log(struct table *t, struct conn *n) {
// expected-error@+2 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  if (n->prev) n->prev->next = n->next; else t->head = n->next;
  if (n->next) n->next->prev = n->prev;
  log1(NULL);
  free(n->name);
  free(n);
}
void consume(char *WEAVEC_OWNED s);
void drop_give(struct table *t, struct conn *n) {
// expected-error@+2 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  if (n->prev) n->prev->next = n->next; else t->head = n->next;
  if (n->next) n->next->prev = n->prev;
  consume(n->name);
  free(n);
}
void drop_maybe(struct table *t, struct conn *n, int all) {
// expected-error@+2 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'n->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  if (n->prev) n->prev->next = n->next; else t->head = n->next;
  if (n->next) n->next->prev = n->prev;
  if (all) { free(n->name); free(n); }
// expected-error@+1 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
}
