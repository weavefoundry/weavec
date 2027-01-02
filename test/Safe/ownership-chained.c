// RFC 0043 amendment 30: `head = tail = n`: a borrow between passes on the
// owner it was given, and points into where the block went.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct node { int v; };
struct list { struct node *WEAVEC_OWNED head; struct node *tail; };

void first(struct list *l, struct node *WEAVEC_OWNED n) {
  free(l->head);
  l->head = l->tail = n;
}
struct node *WEAVEC_OWNED two(struct node *WEAVEC_OWNED n) {
  struct node *WEAVEC_OWNED head = NULL, *tail = NULL;
  head = tail = n;
  tail->v = 1;
  return head;
}

// The block has one owner, and what points to it ends with it.
void twice(struct node *WEAVEC_OWNED n) {
  struct node *WEAVEC_OWNED head = NULL, *tail = NULL;
  head = tail = n;
  free(head);
  tail->v = 1; // expected-error {{'tail' points into what 'head' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
void again(struct node *WEAVEC_OWNED n) {
  struct node *WEAVEC_OWNED head = NULL, *tail = NULL;
  head = tail = n;
  free(n); // expected-error {{[weavec-safe:owner-moved]}}
  free(head);
}
void borrowed(struct node *n) {
  struct node *WEAVEC_OWNED head = NULL, *tail = NULL;
  head = tail = n; // expected-error {{[weavec-safe:owner-source]}}
  free(head);
  (void)tail;
}
