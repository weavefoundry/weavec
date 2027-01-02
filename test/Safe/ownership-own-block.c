// RFC 0043 amendment 230: an owner that is stored in the block it points to
// leaves a block that nothing else owns.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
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
// expected-error@+1 {{'n' is stored in its own block, so that nothing releases it [weavec-safe:owner-leak]}}
void itself(struct node *WEAVEC_OWNED n) { n->next = n; }
void later(struct node *WEAVEC_OWNED n) {
  n->next = NULL;
// expected-error@+1 {{'n' is stored in its own block, so that nothing releases it [weavec-safe:owner-leak]}}
  n->next = n;
}
void of_a_list(struct list *l) {
  if (l->head)
// expected-error@+1 {{'l->head' is stored in its own block, so that nothing releases it [weavec-safe:owner-leak]}}
    l->head->next = l->head;
// expected-error@+1 {{'l->head' is left moved when 'of_a_list' returns [weavec-safe:owner-moved]}}
}
// A ring is a list whose last node only refers to the first.
void ring(struct list *l, struct node *WEAVEC_OWNED n) {
  n->prev = n;
  n->next = l->head;
  l->head = n;
}
