// RFC 0043 amendment 95: a function takes the first node, which a local read
// from the list's head, out of the list, and the local owns it then.
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -O2 -DRUN %s -o %t && %t | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

struct node {
  int key;
  struct node *prev, *WEAVEC_OWNED next;
};
struct list {
  struct node *WEAVEC_OWNED head, *tail;
  size_t n;
};
static void unlink_node(struct list *l, struct node *n) {
  if (n->prev)
    n->prev->next = n->next;
  else
    l->head = n->next;
  if (n->next)
    n->next->prev = n->prev;
  else
    l->tail = n->prev;
  n->prev = n->next = NULL;
}
static void push(struct list *l, struct node *WEAVEC_OWNED n) {
  n->next = l->head;
  n->prev = NULL;
  if (l->head)
    l->head->prev = n;
  else
    l->tail = n;
  l->head = n;
  l->n++;
}
void clear(struct list *l) {
  while (l->head) {
    struct node *n = l->head;
    unlink_node(l, n);
    free(n);
    l->n--;
  }
}
void clear_assigned(struct list *l) {
  struct node *n;
  while ((n = l->head) != NULL) {
    unlink_node(l, n);
    free(n);
    l->n--;
  }
}
void drop_first(struct list *l) {
  struct node *n = l->head;
  if (!n)
    return;
  unlink_node(l, n);
  free(n);
  l->n--;
}
void first_to(struct list *from, struct list *to) {
  struct node *n = from->head;
  if (n) {
    unlink_node(from, n);
    from->n--;
    push(to, n);
  }
}
int main(void) {
  struct list a = {0}, b = {0};
  for (int i = 0; i < 6; i++) {
    struct node *n = calloc(1, sizeof *n);
    if (!n)
      abort();
    n->key = i;
    push(&a, n);
  }
  drop_first(&a);
  first_to(&a, &b);
  first_to(&a, &b);
  // CHECK: 3 2 2 3
  printf("%zu %d %zu %d\n", a.n, a.head ? a.head->key : -1, b.n,
         b.head ? b.head->key : -1);
  clear_assigned(&b);
  while (a.head) {
    struct node *n = a.head;
    unlink_node(&a, n);
    free(n);
  }
  return 0;
}

#ifndef RUN
void leaks(struct list *l) {
  struct node *n = l->head;
  if (n)
    unlink_node(l, n);
} // expected-error {{'n' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
void too_early(struct list *l) {
  struct node *n = l->head;
  if (!n)
    return;
  free(n); // expected-error {{'n' is given up while 'l->head' still owns its block [weavec-safe:owner-moved]}}
  unlink_node(l, n); // expected-error {{'n' is used after it was released by 'free' [weavec-safe:stale-borrow]}}
} // expected-error {{'n' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
void twice(struct list *l) {
  struct node *n = l->head;
  if (!n)
    return;
  unlink_node(l, n);
  free(n);
  free(n); // expected-error {{'n' is used after}}
}
#endif
