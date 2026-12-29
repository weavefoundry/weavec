// RFC 0043 amendment 215: a local whose address starts a pointer to the place
// where the next node goes owns the list, and that pointer, moved on through
// itself (`tail = &(*tail)->next`), is in a block that the local leads to.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <weavec.h>
struct node { int value; struct node *WEAVEC_OWNED next; };
struct list { struct node *WEAVEC_OWNED head; };
static void node_free(struct node *WEAVEC_OWNED n) { while (n != NULL) { struct node *WEAVEC_OWNED next = n->next; n->next = NULL; free(n); n = next; } }
static struct node *WEAVEC_OWNED node_make(int v) { struct node *WEAVEC_OWNED n = calloc(1, sizeof *n); if (n == NULL) abort(); n->value = v; return n; }
int g1(int k) {
  struct node *first = NULL;
  struct node **tail = &first;
  for (int i = 0; i < k; i++) { struct node *n = node_make(i); *tail = n; tail = &n->next; }
  int sum = 0;
  for (const struct node *n = first; n != NULL; n = n->next) sum += n->value;
  node_free(first);
  return sum;
}
struct node *WEAVEC_OWNED g2(int k) {
  struct node *first = NULL;
  struct node **tail = &first;
  for (int i = 0; i < k; i++) { *tail = node_make(i); tail = &(*tail)->next; }
  return first;
}
void g3(struct list *l, int k) {
  struct node *first = NULL, **tail = &first;
  for (int i = 0; i < k; i++) { *tail = node_make(i); tail = &(*tail)->next; }
  node_free(l->head);
  l->head = first;
}
int w1(int k) {
  struct node *first = NULL;
  struct node **tail = &first;
  *tail = node_make(k);
  tail = &(*tail)->next;
// expected-error@+1 {{returning while 'first' may still own its block [weavec-safe:owner-leak]}}
  if (k > 3) return 0;
  node_free(first);
  return 1;
}
int w2(int k) {
  struct node *first = NULL;
  struct node **tail = &first;
// expected-error@+1 {{'node_make' returns an owner and '*tail' is not one: the block would have no owner [weavec-safe:owner-leak]}}
  *tail = node_make(k);
// expected-error@+1 {{argument 1 of 'node_free' is an owner and 'first' is a borrow, not an owner [weavec-safe:owner-source]}}
  node_free(first);
  return first->value;
}
void w3(int k) {
  struct node *first = NULL;
  struct node **tail = &first;
  *tail = node_make(k);
  tail = &(*tail)->next;
  node_free(first);
  first = NULL;
// expected-error@+1 {{'tail' points into what 'first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  *tail = node_make(k);
// expected-error@+1 {{'first' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
struct node *w4(int k) {
  struct node *first = NULL;
  struct node **tail = &first;
  *tail = node_make(k);
  tail = &(*tail)->next;
// expected-error@+1 {{'first' owns a block and 'w4' does not return an owner [weavec-safe:owner-leak]}}
  return first;
}
void w5(int k) {
  struct node *first = NULL;
  struct node **tail = &first;
// expected-error@+1 {{'node_make' returns an owner and '*tail' is not one: the block would have no owner [weavec-safe:owner-leak]}}
  *tail = node_make(k);
// expected-error@+1 {{argument 1 of 'node_free' is an owner and 'first' is a borrow, not an owner [weavec-safe:owner-source]}}
  node_free(first);
// expected-error@+1 {{argument 1 of 'node_free' is an owner and 'first' is a borrow, not an owner [weavec-safe:owner-source]}}
  node_free(first);
}
void w6(struct list *l, int k) {
  struct node *first = NULL;
  struct node **tail = &first;
// expected-error@+1 {{'node_make' returns an owner and '*tail' is not one: the block would have no owner [weavec-safe:owner-leak]}}
  *tail = node_make(k);
  node_free(l->head);
// expected-error@+1 {{'l->head' is an owner and 'first' is a borrow, not an owner [weavec-safe:owner-source]}}
  l->head = first;
// expected-error@+1 {{argument 1 of 'node_free' is an owner and 'first' is a borrow, not an owner [weavec-safe:owner-source]}}
  node_free(first);
}
int g4(const struct list *l, int k) {
  struct node *const *at = &l->head;
  while (*at != NULL && (*at)->value != k) at = &(*at)->next;
  return *at != NULL;
}
int w7(struct list *l, int k) {
  struct node *first = l->head;
  struct node **tail = &first;
  while (*tail != NULL) tail = &(*tail)->next;
  *tail = node_make(k);
// expected-error@+2 {{returning while 'first' may still own its block [weavec-safe:owner-leak]}}
// expected-error@+1 {{'l->head' is left moved when 'w7' returns [weavec-safe:owner-moved]}}
  return first->value;
}
void x3(int k) {
  struct node *WEAVEC_OWNED first = NULL;
  struct node *WEAVEC_OWNED *tail = &first;
  *tail = node_make(k);
  tail = &(*tail)->next;
  node_free(first);
  first = NULL;
// expected-error@+1 {{'tail' points into what 'first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  *tail = node_make(k);
// expected-error@+1 {{'first' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
void x31(int k) {
  struct node *WEAVEC_OWNED first = node_make(k);
  struct node *WEAVEC_OWNED *tail = &first->next;
  node_free(first);
// expected-error@+1 {{'tail' points into what 'first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  *tail = node_make(k);
}
void x32(int k) {
  struct node *WEAVEC_OWNED first = node_make(k);
  struct node *WEAVEC_OWNED *tail = &first;
  tail = &first->next;
  node_free(first);
// expected-error@+1 {{'tail' points into what 'first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  *tail = node_make(k);
}
void x33(int k) {
  struct node *WEAVEC_OWNED first = node_make(k);
  struct node *WEAVEC_OWNED *tail = &first;
  tail = &(*tail)->next;
  node_free(first);
// expected-error@+1 {{'tail' points into what 'first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  *tail = node_make(k);
}
void x34(int k) {
  struct node *WEAVEC_OWNED first = node_make(k);
  struct node *WEAVEC_OWNED *tail = &first;
  if (k) tail = &(*tail)->next;
  node_free(first); first = NULL;
// expected-error@+1 {{'tail' points into what 'first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  *tail = node_make(k);
  node_free(first);
}
int x35(int k) {
  struct node *WEAVEC_OWNED first = node_make(k);
  struct node *WEAVEC_OWNED *tail = &first;
  tail = &(*tail)->next;
  node_free(first);
// expected-error@+2 {{'tail' points into what 'first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'*tail' may be 'first', which was moved to 'node_free' [weavec-safe:owner-moved]}}
  return *tail == NULL;
}
int x36(struct list *l) {
  struct node *WEAVEC_OWNED *tail = &l->head;
  if (*tail == NULL) return 0;
  tail = &(*tail)->next;
  node_free(l->head); l->head = NULL;
// expected-error@+1 {{'tail' points into what 'l->head' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  return *tail == NULL;
}
void y3(int k) {
  struct node *WEAVEC_OWNED first = node_make(k);
  struct node *WEAVEC_OWNED *tail = &first->next;
  node_free(first); first = NULL;
// expected-error@+1 {{'tail' points into what 'first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  *tail = node_make(k);
}
void y4(int k) {
  struct node *WEAVEC_OWNED first = node_make(k);
  int *tail = &first->value;
  node_free(first); first = NULL;
// expected-error@+1 {{'tail' points into what 'first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  *tail = 1;
}
int y5(int k) {
  struct node *WEAVEC_OWNED first = node_make(k);
  struct node *WEAVEC_OWNED *tail = &first->next;
  node_free(first);
// expected-error@+1 {{'tail' points into what 'first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  return *tail == NULL;
}
int y6(int k) {
  struct node *WEAVEC_OWNED first = node_make(k);
  struct node *WEAVEC_OWNED *tail = &first->next;
  node_free(first);
// expected-error@+1 {{'tail' points into what 'first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  if (*tail) return 1;
  return 0;
}
int y7(int k) {
  struct node *WEAVEC_OWNED first = node_make(k);
  const struct node *n = first;
  node_free(first);
// expected-error@+1 {{'n' points into what 'first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  if (n->next) return 1;
  return 0;
}
int y8(int k) {
  struct node *WEAVEC_OWNED first = node_make(k);
  const struct node *n = first;
  node_free(first);
// expected-error@+1 {{'n' points into what 'first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  return n->next == NULL;
}
int y9(int k) {
  struct node *WEAVEC_OWNED first = node_make(k);
  struct node *WEAVEC_OWNED *tail = &first;
  tail = &(*tail)->next;
  node_free(first);
// expected-error@+2 {{'tail' points into what 'first' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'*tail' may be 'first', which was moved to 'node_free' [weavec-safe:owner-moved]}}
  if (*tail) return 1;
  return 0;
}
int y10(struct list *l) {
  struct node *WEAVEC_OWNED *tail = &l->head;
  if (*tail == NULL) return 0;
  tail = &(*tail)->next;
  node_free(l->head); l->head = NULL;
// expected-error@+1 {{'tail' points into what 'l->head' owned before it was moved to 'node_free' [weavec-safe:stale-borrow]}}
  if ((*tail)->value) return 1;
  return 0;
}
