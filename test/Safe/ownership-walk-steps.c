// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0043, amendment 200: `n = rest;`, and what follows until the walk goes on
// from `n`.
#include <stdlib.h>
#include <weavec.h>
struct node { struct node *WEAVEC_OWNED next; char *WEAVEC_OWNED name; int rank; };
struct list { struct node *WEAVEC_OWNED head; };
void sink(int value);

// What is done with a node before the list goes on from it: its own members are
// read, changed and released, and no link of it is.
void collect(struct list *l) {
  struct node *sorted = NULL;
  struct node *rest = l->head;
  l->head = NULL;
  while (rest) {
    struct node *n = rest;
    int r = n->rank;
    sink(r);
    n->rank++;
    rest = n->next;
    n->next = sorted;
    sorted = n;
  }
  l->head = sorted;
}

void release_name(struct list *l) {
  struct node *p = l->head;
  l->head = NULL;
  while (p) {
    struct node *n = p;
    free(n->name);
    p = p->next;
    free(n);
  }
}

void report(struct list *l) {
  struct node *p = l->head;
  l->head = NULL;
  while (p) {
    struct node *n = p;
    sink(n->rank);
    p = p->next;
    free(n->name);
    free(n);
  }
}

// A node that is skipped is lost, one that the list still has is not freed,
// and one that was is not read.
void skip_some(struct list *l) {
  struct node *p = l->head;
  l->head = NULL;
  while (p) {
    struct node *n = p;
    int r = n->rank;
    p = n->next;
// expected-error@+1 {{'n' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
    if (r) continue;
    free(n->name);
    free(n);
  }
}

void list_keeps_it(struct list *l) {
  struct node *p = l->head;
  while (p) {
    struct node *n = p;
    int r = n->rank;
    p = n->next;
    free(n->name);
    free(n);
    sink(r);
  }
// expected-error@+1 {{'l->head' is left moved when 'list_keeps_it' returns [weavec-safe:owner-moved]}}
}

void read_after(struct list *l) {
  struct node *p = l->head;
  l->head = NULL;
  while (p) {
    struct node *n = p;
    int r = n->rank;
    p = n->next;
    free(n->name);
    free(n);
// expected-error@+1 {{'n' is used after it was released by 'free' [weavec-safe:owner-moved]}}
    sink(n->rank + r);
  }
}
