// RFC 0042 amendment 31, RFC 0043 amendment 51: `push(&l->head, n)`, the
// address of an owner in a struct for a parameter 'T *WEAVEC_OWNED *', is
// followed as the address of a local owner is, and a callee that keeps its
// result in a plain local leaves the list empty where it returns null.
// RUN: not %weavec_cc -std=gnu17 -fweavec-safe -fsyntax-only -ferror-limit=0 %s 2>&1 | FileCheck %s --implicit-check-not=error:
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -DGOOD %s -o %t && %t
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
  int value;
};
struct list {
  struct node *WEAVEC_OWNED head;
  struct node *tail;
};
struct pair {
  struct node *WEAVEC_OWNED a, *WEAVEC_OWNED b;
};
struct table {
  struct node *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) slots;
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) items;
  size_t n;
};

static void push(struct node *WEAVEC_OWNED *head, struct node *WEAVEC_OWNED n) {
  if (n->next)
    abort();
  n->next = *head;
  *head = n;
}
static struct node *WEAVEC_OWNED pop(struct node *WEAVEC_OWNED *head) {
  struct node *n = *head;
  if (n) {
    *head = n->next;
    n->next = NULL;
  }
  return n;
}
static void node_free(struct node *WEAVEC_OWNED n) {
  if (n->next)
    abort();
  free(n->name);
  free(n);
}
static void set(char *WEAVEC_OWNED *to, const char *text) {
  char *copy = strdup(text);
  if (!copy)
    abort();
  free(*to);
  *to = copy;
}
static void swap(struct node *WEAVEC_OWNED *a, struct node *WEAVEC_OWNED *b) {
  struct node *t = *a;
  *a = *b;
  *b = t;
}

int add(struct list *l, int value) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return -1;
  n->value = value;
  set(&n->name, "node");
  push(&l->head, n);
  set(&l->head->name, "first");
  return 0;
}
void swap_heads(struct pair *p) { swap(&p->a, &p->b); }
void swap_slots(struct table *t, size_t i, size_t j) {
  if (i < t->n && j < t->n)
    swap(&t->slots[i], &t->slots[j]);
}
// The loop ends where `pop` left the list empty.
int total(void) {
  struct list l = {0};
  int sum = 0;
  for (int i = 1; i <= 3; ++i)
    if (add(&l, i) != 0)
      break;
  struct node *n;
  while ((n = pop(&l.head)) != NULL) {
    sum = sum * 10 + n->value;
    node_free(n);
  }
  return sum;
}

#ifdef GOOD
int main(void) { return total() != 321; }
#else
// Null for another reason: the list may still hold nodes.
static struct node *WEAVEC_OWNED pop_marked(struct node *WEAVEC_OWNED *head) {
  struct node *n = *head;
  if (n && n->value) {
    *head = n->next;
    n->next = NULL;
  } else {
    n = NULL;
  }
  return n;
}
void leaks(void) {
  struct list l = {0};
  add(&l, 0);
  struct node *n;
  while ((n = pop_marked(&l.head)) != NULL)
    node_free(n);
  // CHECK: ownership-slots.c:[[@LINE+1]]:{{[0-9]+}}: error: 'l.head' goes out of scope while it may still own its block [weavec-safe:owner-leak]
}
int borrowed(struct list *l) {
  struct node *n = l->head;
  if (!n)
    return 0;
  struct node *first = pop(&l->head);
  if (first)
    node_free(first);
  // CHECK: ownership-slots.c:[[@LINE+1]]:{{[0-9]+}}: error: 'n' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]
  return n->value;
}
void given(struct node *WEAVEC_OWNED n) {
  // CHECK: ownership-slots.c:[[@LINE+1]]:{{[0-9]+}}: error: 'n' is moved to 'push' (argument 2) and passed to it again (argument 1) [weavec-safe:owner-moved]
  push(&n->next, n);
}
void referred(struct list *l) {
  // CHECK: ownership-slots.c:[[@LINE+2]]:{{[0-9]+}}: error: '&l->tail->name' is reached through the reference 'l->tail' and cannot be replaced from here [weavec-safe:owner-path]
  if (l->tail)
    set(&l->tail->name, "last");
}
// Two arguments that reach one owner.
void both(struct node *WEAVEC_OWNED *head, struct list *l);
void overlapping(struct list *l, struct pair *p) {
  // CHECK: ownership-slots.c:[[@LINE+1]]:{{[0-9]+}}: error: 'l' and '&l->head' overlap, and 'both' may change owners through argument 1 [weavec-safe:call-alias]
  both(&l->head, l);
  // CHECK: ownership-slots.c:[[@LINE+1]]:{{[0-9]+}}: error: '&p->a' and '&p->a' overlap, and 'swap' may change owners through argument 1 [weavec-safe:call-alias]
  swap(&p->a, &p->a);
  if (p->a)
    // CHECK: ownership-slots.c:[[@LINE+1]]:{{[0-9]+}}: error: '&p->a->next' and '&p->a' overlap, and 'swap' may change owners through argument 1 [weavec-safe:call-alias]
    swap(&p->a, &p->a->next);
}
// The address is only for the call, and a count stays with its pointer.
struct keep {
  struct node *WEAVEC_OWNED *at;
};
void hold(struct keep *k, struct node *WEAVEC_OWNED *WEAVEC_ESCAPES at);
void ints(int *WEAVEC_OWNED *p);
void refused(struct keep *k, struct list *l, struct table *t) {
  // CHECK: ownership-slots.c:[[@LINE+1]]:{{[0-9]+}}: error: 'l' is borrowed for this call and cannot be passed to the escaping parameter 'at' [weavec-safe:escape]
  hold(k, &l->head);
  // CHECK: ownership-slots.c:[[@LINE+1]]:{{[0-9]+}}: error: the address of a pointer field cannot leave a safe function [weavec-safe:field-address]
  ints(&t->items);
}
#endif
