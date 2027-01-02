// Links in a struct that a node embeds, `n->link.next`, are the node's as
// `n->next` is (RFC 0043, amendment 149).
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
#include <stdlib.h>
#include <weavec.h>

struct node {
  int key;
  struct {
    struct node *WEAVEC_OWNED next;
    struct node *prev;
  } link;
};
struct list {
  struct node *WEAVEC_OWNED head;
  struct node *tail;
  struct node *WEAVEC_OWNED spare;
};

void push(struct list *l, struct node *WEAVEC_OWNED n) {
  n->link.next = l->head;
  n->link.prev = NULL;
  if (l->head != NULL)
    l->head->link.prev = n;
  else
    l->tail = n;
  l->head = n;
}

void unlinked(struct list *l, struct node *n) {
  if (n->link.prev != NULL)
    n->link.prev->link.next = n->link.next;
  else
    l->head = n->link.next;
  if (n->link.next != NULL)
    n->link.next->link.prev = n->link.prev;
  else
    l->tail = n->link.prev;
  n->link.next = NULL;
  free(n);
}

void removed(struct list *l, int key) {
  struct node *WEAVEC_OWNED *at = &l->head;
  while (*at != NULL && (*at)->key != key)
    at = &(*at)->link.next;
  if (*at != NULL) {
    struct node *n = *at;
    *at = n->link.next;
    free(n);
  }
}

void replaced(struct list *l, struct node *old) {
  struct node *n = calloc(1, sizeof *n);
  if (n == NULL)
    abort();
  n->link.next = old->link.next;
  n->link.prev = old->link.prev;
  if (old->link.prev != NULL)
    old->link.prev->link.next = n;
  else
    l->head = n;
  old->link.next = NULL;
  free(old);
}

void drained(struct list *l) {
  struct node *n = l->head;
  l->head = NULL;
  while (n != NULL) {
    struct node *next = n->link.next;
    free(n);
    n = next;
  }
}

// Two structs of links in one node: each is a place of its own.
struct entry {
  int key;
  struct {
    struct entry *WEAVEC_OWNED next;
  } chain, spare;
};
void apart(struct entry *e) {
  struct entry *next = e->chain.next;
  if (e->spare.next != NULL) {
    if (e->spare.next->chain.next != NULL || e->spare.next->spare.next != NULL)
      abort();
    free(e->spare.next);
    e->spare.next = NULL;
  }
  if (next != NULL)
    next->key++;
}
void together(struct entry *e) {
  struct entry *next = e->chain.next;
  if (next == NULL || next->chain.next != NULL || next->spare.next != NULL)
    return;
  free(e->chain.next); // expected-note {{the block was given up here}}
  e->chain.next = NULL;
  next->key++; // expected-error {{'next' points into what 'e->chain.next' owned before it was released by 'free'}} expected-note {{'weavec explain stale-borrow' explains this rule}}
}

void lost(struct node *n, struct node *WEAVEC_OWNED m) {
  if (n->link.next != NULL)
    return; // expected-error {{returning while 'm' may still own its block}} expected-note {{release 'm'}}
  n->link.next = m;
}

void stale(struct list *l) {
  if (l->head == NULL)
    return;
  struct node *next = l->head->link.next;
  drained(l); // expected-note {{take 'next' again after the call}}
  if (next != NULL)
    next->key++; // expected-error {{'next' was taken from 'l' before the call to 'drained'}}
}
