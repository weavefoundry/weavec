// RFC 0043 amendment 70: a node leaves a list linked both ways through the
// link back, in constant time. The compiler adds a test that the place it is
// taken out of owns it (test/Guards/unlink-owner.c).
// RUN: %weavec_cc -DACCEPT -fsyntax-only %s
// RUN: not %weavec_cc -fsyntax-only %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:
#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

struct node {
  struct node *WEAVEC_OWNED next;
  struct node *prev;
  char *WEAVEC_OWNED name;
  int key;
};
struct list {
  struct node *WEAVEC_OWNED head;
  struct node *tail;
};

// As every C program writes it.
struct node *WEAVEC_OWNED detach(struct list *l, struct node *n) {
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
void list_remove(struct list *l, struct node *n) {
  if (n->next)
    n->next->prev = n->prev;
  else
    l->tail = n->prev;
  if (n->prev)
    n->prev->next = n->next;
  else
    l->head = n->next;
  free(n->name);
  free(n);
}
// To the front, with no function between.
void touch(struct list *l, struct node *n) {
  if (!n->prev)
    return;
  n->prev->next = n->next;
  if (n->next)
    n->next->prev = n->prev;
  else
    l->tail = n->prev;
  n->prev = NULL;
  n->next = l->head;
  if (l->head)
    l->head->prev = n;
  l->head = n;
}
// A local, found by a loop, and one that a reference gives.
void drop(struct list *l, int key) {
  struct node *n;
  for (n = l->head; n; n = n->next)
    if (n->key == key)
      break;
  if (!n)
    return;
  if (n->prev)
    n->prev->next = n->next;
  else
    l->head = n->next;
  if (n->next)
    n->next->prev = n->prev;
  else
    l->tail = n->prev;
  free(n->name);
  free(n);
}
void drop_last(struct list *l) {
  struct node *n = l->tail;
  if (!n)
    return;
  if (n->prev)
    n->prev->next = n->next;
  else
    l->head = n->next;
  l->tail = n->prev;
  free(n->name);
  free(n);
}
void use(struct list *l) {
  if (l->tail)
    list_remove(l, l->tail);
  struct node *n = l->tail ? detach(l, l->tail) : NULL;
  if (!n)
    return;
  free(n->name);
  free(n);
}

// A static function that leaves the node it took out to its callers.
static void take_out(struct list *l, struct node *n) {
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
static void put_first(struct list *l, struct node *WEAVEC_OWNED n) {
  n->prev = NULL;
  n->next = l->head;
  if (l->head)
    l->head->prev = n;
  else
    l->tail = n;
  l->head = n;
}
void to_front(struct list *l, struct node *n) {
  if (n == l->head)
    return;
  take_out(l, n);
  put_first(l, n);
}
void evict(struct list *l) {
  struct node *n = l->tail;
  if (!n)
    return;
  take_out(l, n);
  free(n->name);
  free(n);
}
// The links read first.
void remove_read(struct list *l, struct node *n) {
  struct node *prev = n->prev, *next = n->next;
  if (prev)
    prev->next = next;
  else
    l->head = next;
  if (next)
    next->prev = prev;
  else
    l->tail = prev;
  free(n->name);
  free(n);
}

#ifndef ACCEPT
// Nothing owns the node that was taken out.
void lost(struct list *l, struct node *n) {
  if (n->prev)
    n->prev->next = n->next;
  else
    l->head = n->next;
  // CHECK: ownership-both-ways.c:[[#@LINE+1]]:1: error: returning while 'n' may still own its block [weavec-safe:owner-leak]
}
// On one path it is still in the list.
void sometimes(struct list *l, struct node *n) {
  if (n->prev)
    n->prev->next = n->next;
  // CHECK: ownership-both-ways.c:[[#@LINE+1]]:8: error: 'n' is used after it was taken out of the place that owns it on some paths only [weavec-safe:owner-moved]
  free(n);
}
// A caller's pointer to a node that the function released, and one to what
// some node owns.
int stale(struct list *l) {
  struct node *n = l->tail;
  if (!n)
    return 0;
  const char *name = l->head->name;
  list_remove(l, n);
  // CHECK: ownership-both-ways.c:[[#@LINE+1]]:15: error: 'name' was taken from 'l' before the call to 'list_remove', which may release or replace what 'l' owns [weavec-safe:stale-borrow]
  if (name && name[0])
    return 1;
  // CHECK: ownership-both-ways.c:[[#@LINE+1]]:10: error: 'n' is used after it was released by 'list_remove' [weavec-safe:stale-borrow]
  return n->key;
}
int after(struct node *n) {
  n->prev->next = n->next;
  free(n->name);
  free(n);
  // CHECK: ownership-both-ways.c:[[#@LINE+1]]:10: error: 'n' is used after it was released by 'free' [weavec-safe:owner-moved]
  return n->key;
}
// The rest of the list would be reached twice.
struct node *WEAVEC_OWNED still(struct node *n) {
  n->prev->next = n->next;
  // CHECK: ownership-both-ways.c:[[#@LINE+1]]:10: error: 'n' is returned while 'n->next' was moved out of it and not assigned [weavec-safe:owner-moved]
  return n;
}
// What the static function left is this one's to release.
void forgotten(struct list *l) {
  struct node *n = l->tail;
  if (!n)
    return;
  take_out(l, n);
  // CHECK: ownership-both-ways.c:[[#@LINE+1]]:1: error: 'n' goes out of scope while it may still own its block [weavec-safe:owner-leak]
}
void nobody(struct list *l) {
  if (l->tail)
    // CHECK: ownership-both-ways.c:[[#@LINE+1]]:17: error: 'take_out' takes the block of 'l->tail' out of the place that owns it, and nothing here owns it then [weavec-safe:owner-leak]
    take_out(l, l->tail);
}
#endif
