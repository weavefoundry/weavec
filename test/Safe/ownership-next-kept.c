// RFC 0043 amendment 141: the node after one that a function takes out of the
// list and frees is there afterwards.
// RUN: %weavec_cc -fweavec-safe -fsyntax-only -Xclang -verify %s
// RUN: %weavec_cc -fweavec-safe -DRUN %s -o %t && %t
#include <stdlib.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  struct node *prev;
  int v;
};
struct list {
  struct node *WEAVEC_OWNED head;
  struct node *tail;
};
static void drop(struct list *l, struct node *n) {
  if (n->prev)
    n->prev->next = n->next;
  else
    l->head = n->next;
  if (n->next)
    n->next->prev = n->prev;
  else
    l->tail = n->prev;
  free(n);
}
static void drop_by_helper(struct list *l, struct node *n) {
  drop(l, n);
}
static int push(struct list *l, int v) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return -1;
  n->v = v;
  n->next = l->head;
  if (n->next)
    n->next->prev = n;
  else
    l->tail = n;
  l->head = n;
  return 0;
}
void remove_all(struct list *l, int v) {
  struct node *n = l->head;
  while (n) {
    struct node *next = n->next;
    if (n->v == v)
      drop(l, n);
    n = next;
  }
}
void remove_each(struct list *l) {
  for (struct node *n = l->head, *next; n; n = next) {
    next = n->next;
    drop_by_helper(l, n);
  }
}
int remove_first(struct list *l) {
  struct node *n = l->head;
  if (!n)
    return 0;
  struct node *next = n->next;
  drop(l, n);
  return next ? next->v : 0;
}

#ifndef RUN
void uses_the_node(struct list *l) {
  for (struct node *n = l->head, *next; n; n = next) {
    next = n->next;
    drop(l, n); // expected-note {{released here; use it before this}}
    n->v = 0; // expected-error {{'n' is used after it was released by 'drop' [weavec-safe:stale-borrow]}} expected-note {{explains this rule}}
  }
}
// `other` may be the node that goes.
int uses_another(struct list *l, struct node *n) {
  struct node *other = l->head;
  drop(l, n); // expected-note {{take 'other' again after the call}}
  return other ? other->v : 0; // expected-error {{'other' was taken from 'l' before the call to 'drop', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
}
// This one frees the next node, too.
static void drop_two(struct list *l, struct node *n) {
  struct node *next = n->next;
  if (next)
    drop(l, next);
  drop(l, n);
}
void removes_pairs(struct list *l) {
  struct node *n = l->head;
  while (n) {
    struct node *next = n->next;
    drop_two(l, n); // expected-note {{take 'next' again after the call}}
    n = next; // expected-error {{'next' was taken from 'l' before the call to 'drop_two', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  }
}
#endif

int main(void) {
  struct list l = {0};
  for (int i = 0; i < 9; i++)
    if (push(&l, i % 3) != 0)
      abort();
  if (remove_first(&l) != 1)
    abort();
  remove_all(&l, 1);
  int n = 0;
  for (struct node *at = l.head; at; at = at->next)
    n += at->v == 1 ? 100 : 1;
  remove_each(&l);
  if (l.head)
    abort();
  return n == 5 && l.tail == NULL ? 0 : 1;
}
