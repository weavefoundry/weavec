// RFC 0043 amendment 46: a call may be given a pointer into what it changes
// where the callee only compares it or stores it, or is guarded.
// RUN: not %weavec_cc -fweavec-safe -fsyntax-only -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdlib.h>
#include <weavec.h>

struct node {
  int key;
  struct node *prev;
  struct node *WEAVEC_OWNED next;
};
struct list {
  struct node *WEAVEC_OWNED head;
  struct node *tail;
};

// CHECK-NOT: error:
// Finds the owner of `n` from the head, and takes the node out.
static struct node *WEAVEC_OWNED take(struct list *l, const struct node *n) {
  struct node **link = &l->head;
  while (*link && *link != n)
    link = &(*link)->next;
  struct node *taken = *link;
  if (!taken)
    return NULL;
  *link = taken->next;
  taken->next = NULL;
  if (*link)
    (*link)->prev = taken->prev;
  else
    l->tail = taken->prev;
  return taken;
}
void drop_last(struct list *l) {
  if (l->tail)
    free(take(l, l->tail));
}
// A reference is stored as it is.
static void set_tail(struct list *l, struct node *WEAVEC_ESCAPES tail) {
  if (!tail)
    return;
  l->tail = tail;
}
void last(struct list *l) {
  if (l->head)
    set_tail(l, l->head);
}
// The checks when it runs find what a guarded function does wrong.
WEAVEC_GUARDED struct node *WEAVEC_OWNED unlink_node(struct list *l,
                                                     struct node *n) {
  if (n->prev)
    n->prev->next = n->next;
  else
    l->head = n->next;
  if (n->next)
    n->next->prev = n->prev;
  else
    l->tail = n->prev;
  n->next = n->prev = NULL;
  return n;
}
void drop_first(struct list *l) {
  if (l->head)
    free(unlink_node(l, l->head));
}

// The first is read after the change.
static int read_after(struct list *l, const struct node *n) {
  free(take(l, l->head));
  return n->key;
}
static int through(struct list *l, const struct node *n) {
  return read_after(l, n);
}
static int kept(struct list *l, const struct node *n) {
  const struct node *copy = n;
  free(take(l, l->head));
  return copy->key;
}
int elsewhere(struct list *l, const struct node *n);
int calls(struct list *l) {
  if (!l->head)
    return 0;
  // CHECK: [[@LINE+1]]:27: error: 'l->head' and 'l' overlap, and 'read_after' may change owners through argument 1 [weavec-safe:call-alias]
  int sum = read_after(l, l->head);
  // CHECK: note: pass only the pointer the callee changes, or, if 'read_after' changes no owner through argument 1, make that parameter 'const'
  if (l->head)
    // CHECK: [[@LINE+1]]:23: error: 'l->head' and 'l' overlap, and 'through' may change owners through argument 1 [weavec-safe:call-alias]
    sum += through(l, l->head);
  if (l->head)
    // CHECK: [[@LINE+1]]:20: error: 'l->head' and 'l' overlap, and 'kept' may change owners through argument 1 [weavec-safe:call-alias]
    sum += kept(l, l->head);
  if (l->head)
    // CHECK: [[@LINE+1]]:25: error: 'l->head' and 'l' overlap, and 'elsewhere' may change owners through argument 1 [weavec-safe:call-alias]
    sum += elsewhere(l, l->head);
  return sum;
}
// And what the caller took from there before the call is gone after it.
int stale(struct list *l) {
  struct node *n = l->head;
  if (!n)
    return 0;
  free(take(l, n));
  // CHECK: [[@LINE+1]]:10: error: 'n' was taken from 'l' before the call to 'take', which may release or replace what 'l' owns [weavec-safe:stale-borrow]
  return n->key;
}
// CHECK: 5 errors generated
