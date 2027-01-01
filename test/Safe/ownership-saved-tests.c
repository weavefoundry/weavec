// RFC 0043 amendment 313: a test that a local keeps says later what it said
// then.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct node {
  struct node *WEAVEC_OWNED next;
  int key;
};
struct list {
  struct node *WEAVEC_OWNED first;
  struct node *last;
  int count;
};
void look(const struct list *l);
void change(struct list *l);
void push(struct list *l, struct node *WEAVEC_OWNED n) {
  const bool empty = l->first == NULL;
  n->key = l->count++;
  if (empty)
    l->first = n;
  else
    free(n);
}
void push_when_not(struct list *l, struct node *WEAVEC_OWNED n) {
  bool full = l->first != NULL || l->count > 0;
  if (!full)
    l->first = n;
  else
    free(n);
}
void wrong_way(struct list *l, struct node *WEAVEC_OWNED n) {
  bool empty = l->first == NULL;
  if (!empty)
// expected-error@+1 {{'l->first' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    l->first = n;
  else
    free(n);
}
void either_way(struct list *l, struct node *WEAVEC_OWNED n) {
  bool empty = l->first == NULL || l->count == 0;
  if (empty)
// expected-error@+1 {{'l->first' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    l->first = n;
  else
    free(n);
}
void changed_since(struct list *l, struct node *WEAVEC_OWNED n) {
  bool empty = l->first == NULL;
  change(l);
  if (empty)
// expected-error@+1 {{'l->first' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    l->first = n;
  else
    free(n);
}
void stored_since(struct list *l, struct node *WEAVEC_OWNED n,
                  struct node *WEAVEC_OWNED m) {
  bool empty = l->first == NULL;
  if (empty)
    l->first = m;
  else
    free(m);
  if (empty)
// expected-error@+1 {{'l->first' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    l->first = n;
  else
    free(n);
}
void other_list(struct list *l, struct list *k, struct node *WEAVEC_OWNED n) {
  bool empty = l->first == NULL;
  l = k;
  if (empty)
// expected-error@+1 {{'k->first' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    l->first = n;
  else
    free(n);
}
void through_pointer(struct list *l, struct node **to,
                     struct node *WEAVEC_OWNED n) {
  bool empty = l->first == NULL;
  *to = n;
  if (empty)
// expected-error@+1 {{'l->first' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    l->first = n;
  else
    free(n);
}
void a_number(struct list *l, int *count, struct node *WEAVEC_OWNED n) {
  bool empty = l->first == NULL;
  *count = 1;
  l->count = 1;
  if (empty == false)
    free(n);
  else
    l->first = n;
}
void wrong_number(struct list *l, struct node *WEAVEC_OWNED n) {
  bool empty = l->first == NULL;
  if (empty == 0)
// expected-error@+1 {{'l->first' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    l->first = n;
  else
    free(n);
}
void set_again(struct list *l, struct node *WEAVEC_OWNED n, int k) {
  bool empty = l->first == NULL;
  if (k)
    empty = true;
  if (empty)
// expected-error@+1 {{'l->first' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    l->first = n;
  else
    free(n);
}
void as_int(struct list *l, struct node *WEAVEC_OWNED n) {
  int empty;
  empty = !l->first;
  if (empty != 0)
    l->first = n;
  else
    free(n);
}
