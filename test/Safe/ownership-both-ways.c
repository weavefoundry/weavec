// RFC 0061 amendment 10: the errors about a node of a list that is linked both
// ways say how it leaves the list.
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
void clear_after(struct node *n);

void drop_last(struct list *l) {
  struct node *last = l->tail;
  if (!last)
    return;
  // CHECK: [[@LINE+2]]:15: error: 'last' is a reference, and 'clear_after' may change the owners below what it points to [weavec-safe:owner-path]
  // CHECK: note: a 'struct node' is owned by one link: go from the head to that link, and take the node out of it ('weavec explain owner-path' shows how, under 'Lists linked both ways')
  clear_after(last);
  // CHECK: [[@LINE+2]]:8: error: 'last' is released by 'free' and is not an owner [weavec-safe:owner-source]
  // CHECK: note: a 'struct node' is owned by one link: go from the head to that link
  free(last);
}

void take_out(struct list *l, struct node *n) {
  if (n->prev)
    // CHECK: [[@LINE+2]]:14: error: 'n->prev->next' is reached through the reference 'n->prev' and cannot be replaced from here [weavec-safe:owner-path]
    // CHECK: note: a 'struct node' is owned by one link: go from the head to that link
    n->prev->next = NULL;
  l->tail = n->prev;
}
void drop_first(struct list *l) {
  if (l->head)
    // CHECK: [[@LINE+2]]:14: error: 'l' and 'l->head' overlap, and 'take_out' may change owners through argument 2 [weavec-safe:call-alias]
    // CHECK: note: let 'take_out' only compare 'l->head' with the links from the head on, and take it out of the one that owns it
    take_out(l, l->head);
}

// One with no such link keeps its note.
struct plain {
  char *WEAVEC_OWNED name;
};
struct holder {
  struct plain *of;
};
void name_clear(struct plain *p);
void other(struct holder *h) {
  struct plain *p = h->of;
  // CHECK: [[@LINE+2]]:14: error: 'p' is a reference, and 'name_clear' may change the owners below what it points to [weavec-safe:owner-path]
  // CHECK: note: pass the pointer that owns it (a parameter or an owner)
  name_clear(p);
}
