// RFC 0043 §4 and its amendment 18: an owner that the function names one way
// (`b->it->name`) and reaches another (`it->name`, `a[i].name`).
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct item { char *WEAVEC_OWNED name; int v; };
struct box { struct item *WEAVEC_OWNED it; struct item *WEAVEC_OWNED other; };
struct items { struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at; size_t n; };
struct node { struct node *WEAVEC_OWNED next; char *WEAVEC_OWNED key; int v; };
struct list { struct node *WEAVEC_OWNED head; };
void item_print(const struct item *it);
void item_set(struct item *it);

void twice(struct box *b) {
  struct item *it = b->it;
  free(b->it->name);
  free(it->name); // expected-error {{'it->name' may be 'b->it->name', which was released by 'free' [weavec-safe:owner-moved]}}
  it->name = NULL;
  b->it->name = NULL;
}
// CHECK: error: 'it->name' may be 'b->it->name', which was released by 'free' [weavec-safe:owner-moved]
// CHECK: note: given up here; assign 'b->it->name' before anything reaches it another way: 'b->it->name = NULL;'
void read(struct box *b) {
  const struct item *it = b->it;
  free(b->it->name);
  if (it->name) // expected-error {{'it->name' may be 'b->it->name', which was released by 'free' [weavec-safe:owner-moved]}}
    puts("?");
  b->it->name = NULL;
}
void passed(struct box *b) {
  const struct item *it = b->it;
  free(b->it->name);
  item_print(it); // expected-error {{'it' is passed to 'item_print' while 'b->it->name' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  b->it->name = NULL;
}
void copied(struct box *b, struct item *to) {
  struct item *it = b->it;
  free(b->it->name);
  free(to->name);
  *to = *it; // expected-error {{'*it' is copied while 'b->it->name' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  it->name = NULL;
  b->it->name = NULL;
}
void other(struct box *b) {
  struct item *it = b->other;
  free(b->it->name);
  free(it->name);
  it->name = NULL;
  b->it->name = NULL;
}
void cleared_first(struct box *b) {
  struct item *it = b->it;
  free(b->it->name);
  b->it->name = NULL;
  free(it->name);
  it->name = NULL;
}
void either(struct box *b, int c) {
  struct item *it = c ? b->it : b->other;
  free(b->other->name);
  item_print(it); // expected-error {{'it' is passed to 'item_print' while 'b->other->name' was moved out of it}}
  b->other->name = NULL;
}

// The first element, and one at an index.
void first(struct items *l) {
  free(l->at->name);
  free(l->at[0].name); // expected-error {{'l->at[0].name' may be 'l->at->name', which was released by 'free' [weavec-safe:owner-moved]}}
  l->at[0].name = NULL;
  l->at->name = NULL;
}
void first_in_loop(struct items *WEAVEC_DROPS l) {
  free(l->at->name);
  for (size_t i = 0; i < l->n; i++)
    free(l->at[i].name); // expected-error {{'l->at[i].name' may be 'l->at->name', which may have been released by 'free' [weavec-safe:owner-moved]}}
  free(l->at);
  l->at = NULL;
  l->n = 0;
}
void in_loop_again(struct items *WEAVEC_DROPS l) {
  for (size_t i = 1; i < l->n; i++) {
    free(l->at[i].name); // expected-error {{'l->at[i].name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free((l->at + 1)->name); // expected-error {{owner-slot}}
  }
  free(l->at->name);
  free(l->at);
  l->at = NULL;
  l->n = 0;
}
void rest(struct items *WEAVEC_DROPS l) {
  if (l->n) {
    free(l->at->name);
    l->at->name = NULL;
  }
  for (size_t i = 1; i < l->n; i++)
    free(l->at[i].name);
  free(l->at);
  l->at = NULL;
  l->n = 0;
}

// Through a pointer to the link.
void link(struct list *l) {
  struct node *WEAVEC_OWNED *link = &l->head;
  struct node *WEAVEC_OWNED n = l->head;
  if (*link) // expected-error {{'*link' may be 'l->head', which was moved into 'n' [weavec-safe:owner-moved]}}
    puts("?");
  l->head = n;
}
void walk(struct list *l) {
  if (!l->head)
    return;
  struct node *second = l->head->next;
  free(l->head->key);
  for (struct node *n = second; n; n = n->next)
    if (n->key)
      puts("other nodes");
  l->head->key = NULL;
}
void walk_all(struct list *l) {
  if (!l->head)
    return;
  free(l->head->key);
  for (struct node *n = l->head; n; n = n->next)
    if (n->key) // expected-error {{'n->key' may be 'l->head->key', which may have been released by 'free' [weavec-safe:owner-moved]}}
      puts("the first too");
  l->head->key = NULL;
}

// What a store or a call through one says of the other: nothing it said
// before is known.
void stored(struct box *b, char *WEAVEC_OWNED s) {
  struct item *it = b->it;
  free(b->it->name);
  b->it->name = NULL;
  it->name = s;
  if (b->it->name) {
    free(b->it->name);
    free(b->it->name); // expected-error {{'b->it->name' is used after it was released by 'free' [weavec-safe:owner-moved]}}
    b->it->name = NULL;
  }
}
void called(struct box *b) {
  struct item *it = b->it;
  free(b->it->name);
  b->it->name = NULL;
  item_set(it);
  b->it->name = NULL; // expected-error {{'b->it->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
}
struct node *WEAVEC_OWNED fresh(char *WEAVEC_OWNED s) {
  struct node *n = calloc(1, sizeof *n);
  if (!n) {
    free(s);
    return NULL;
  }
  struct node *alias = n;
  alias->key = s;
  free(n); // expected-error {{'n->key' may still own its block when 'n' is released [weavec-safe:owner-leak]}}
  return NULL;
}
struct node *WEAVEC_OWNED fresh_null(void) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return NULL;
  struct node *alias = n;
  alias->key = NULL;
  alias->v = 1;
  free(n);
  return NULL;
}

// A borrow follows its block to a new owner that the function names.
struct queue { struct node *WEAVEC_OWNED head; struct node *tail; };
void follows(struct queue *q, struct node *WEAVEC_OWNED n) {
  if (q->head)
    abort();
  struct node *last = n;
  q->head = n;
  last->v = 1;
  q->tail = last;
}
int follows_then_freed(struct box *b) {
  struct item *it = calloc(1, sizeof *it);
  if (!it)
    return 0;
  struct item *seen = it;
  if (b->it)
    free(b->it->name);
  free(b->it);
  b->it = it;
  int v = seen->v;
  free(b->it->name);
  free(b->it);
  b->it = NULL;
  return v + seen->v; // expected-error {{'seen' points into what 'b->it' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int follows_in(struct list *l, struct node *WEAVEC_OWNED n) {
  struct node *second = n->next;
  struct node *WEAVEC_OWNED old = l->head;
  l->head = n;
  int v = second ? second->v : 0;
  free(l->head->key);
  l->head->key = NULL;
  struct node *WEAVEC_OWNED rest = l->head->next;
  l->head->next = old;
  v += second ? second->v : 0;
  while (rest) {
    struct node *WEAVEC_OWNED next = rest->next;
    free(rest->key);
    free(rest);
    rest = next;
  }
  return v + (second ? second->v : 0); // expected-error {{'second' points into what 'rest' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int follows_a_loop(int count) {
  struct node *WEAVEC_OWNED list = NULL;
  struct node *first = NULL;
  for (int i = 0; i < count; i++) {
    struct node *n = calloc(1, sizeof *n);
    if (!n)
      break;
    if (!first)
      first = n;
    n->next = list;
    list = n;
  }
  int v = first ? first->v : 0;
  while (list) {
    struct node *WEAVEC_OWNED next = list->next;
    free(list->key);
    free(list);
    list = next;
  }
  return v + first->v; // expected-error {{'first' points into what 'list' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
// Not one it does not name, nor one it gives away.
void lost(struct node *WEAVEC_COUNTED_BY(k) into, size_t k, struct node *WEAVEC_OWNED n) {
  struct node *seen = n;
  free(into[k - 1].key);
  into[k - 1].key = NULL;
  if (into[k - 1].next)
    abort();
  into[k - 1].next = n;
  seen->v = 1; // expected-error {{'seen' points into what 'n' owned before it was moved into 'into[k - 1].next' [weavec-safe:stale-borrow]}}
}
