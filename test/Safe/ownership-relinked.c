// RFC 0043 amendment 60: a member whose block was just stored in another place
// may be looked at (compared, tested, or the way to a member that is no owner)
// until something happens to an owner.
//
// RUN: %weavec_cc -DACCEPT -fsyntax-only %s
// RUN: not %weavec_cc -fsyntax-only %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:
#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct node {
  int value;
  struct node *WEAVEC_OWNED next;
  struct node *prev;
};
struct list {
  struct node *WEAVEC_OWNED head;
  struct node *tail;
};

// Takes the node after `at` out of the list.
struct node *WEAVEC_OWNED take_after(struct list *l,
                                    struct node *WEAVEC_ESCAPES at) {
  struct node *n = at->next;
  if (!n)
    return NULL;
  at->next = n->next;
  if (n->next != NULL)
    n->next->prev = at;
  else
    l->tail = at;
  n->next = NULL;
  n->prev = NULL;
  return n;
}
// Through a pointer that is no owner's.
static void unlink_node(struct node *n) {
  n->prev->next = n->next;
  if (n->next)
    n->next->prev = n->prev;
  n->next = NULL;
}
void drop(struct list *l) {
  struct node *n = l->tail;
  if (!n || !n->prev)
    return;
  l->tail = n->prev;
  unlink_node(n);
  free(n);
}
// Put before the head.
void push_front(struct list *l, struct node *WEAVEC_OWNED n) {
  n->next = l->head;
  if (l->head)
    l->head->prev = n;
  else
    l->tail = n;
  l->head = n;
}

#ifndef ACCEPT
void kept(struct node *at, struct node *n, struct node *WEAVEC_OWNED *out) {
  at->next = n->next;
  *out = n->next;
  // CHECK: ownership-relinked.c:[[#@LINE-1]]:10: error: 'n->next' is used after it was moved into 'at->next' [weavec-safe:owner-moved]
  n->next = NULL;
}
void way_to_an_owner(struct node *at, struct node *n) {
  at->next = n->next;
  free(n->next->next);
  // CHECK: ownership-relinked.c:[[#@LINE-1]]:8: error: 'n->next' is used after it was moved into 'at->next' [weavec-safe:owner-moved]
  n->next->next = NULL;
  n->next = NULL;
}
extern void free_all(struct node *WEAVEC_OWNED n);
extern void change(struct node *at);
void after_a_call(struct node *at, struct node *n) {
  at->next = n->next;
  change(at);
  if (n->next)
    n->next->value = 1;
  // CHECK: ownership-relinked.c:[[#@LINE-1]]:5: error: 'n->next' is used after it was moved into 'at->next' [weavec-safe:owner-moved]
  n->next = NULL;
}
void after_a_release(struct node *at, struct node *n) {
  at->next = n->next;
  free_all(at->next);
  at->next = NULL;
  if (n->next)
    n->next->value = 1;
  // CHECK: ownership-relinked.c:[[#@LINE-1]]:5: error: 'n->next' is used after it was moved into 'at->next' [weavec-safe:owner-moved]
  n->next = NULL;
}
#endif
