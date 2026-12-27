// A node whose link went into the list is given to a function of the file that
// releases it and does not reach the link (RFC 0043, amendment 175); to one
// that does, it is not.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct node {
  int uses;
  char *WEAVEC_OWNED name;
  struct node *WEAVEC_OWNED next;
};
struct list {
  struct node *WEAVEC_OWNED head;
};

static void node_free(struct node *WEAVEC_OWNED node) {
  free(node->name);
  free(node);
}
// Through another one, and through itself.
static void node_drop(struct node *WEAVEC_OWNED node, int log) {
  if (log)
    node_drop(node, 0);
  else
    node_free(node);
}
void pop(struct list *l) {
  struct node *first = l->head;
  if (first == NULL)
    return;
  l->head = first->next;
  node_drop(first, 1);
}
void pop_directly(struct list *l) {
  struct node *first = l->head;
  if (first == NULL)
    return;
  l->head = first->next;
  node_free(first);
}

// The rest of the list too.
static void nodes_free(struct node *WEAVEC_OWNED node) {
  if (node->next != NULL)
    nodes_free(node->next);
  free(node->name);
  free(node);
}
void pop_all(struct list *l) {
  struct node *first = l->head;
  if (first == NULL)
    return;
  l->head = first->next;
  nodes_free(first); // expected-error {{'first' is moved to 'nodes_free' while 'first->next' was moved out of it and not assigned}}
}

// Reads the node after.
static int total;
static void node_count(struct node *WEAVEC_OWNED node) {
  struct node *same = node;
  if (same->next != NULL)
    total += same->next->uses;
  free(node->name);
  free(node); // expected-error {{'node->next' may still own its block when 'node' is released}}
}
void pop_counted(struct list *l) {
  struct node *first = l->head;
  if (first == NULL)
    return;
  l->head = first->next;
  node_count(first); // expected-error {{'first' is moved to 'node_count' while 'first->next' was moved out of it and not assigned}}
}

// Called through a pointer too: what it releases there is not known, so the
// program asks whether the link is null.
static void node_end(struct node *WEAVEC_OWNED node) {
  free(node->name);
  free(node);
}
void (*const end)(struct node *WEAVEC_OWNED node) = node_end;
void pop_ended(struct list *l) {
  struct node *first = l->head;
  if (first == NULL)
    return;
  l->head = first->next;
  node_end(first); // expected-error {{'first' is moved to 'node_end' while 'first->next' was moved out of it and not assigned}}
}

// A node that has the rest of the list still.
static void one_free(struct node *WEAVEC_OWNED node) {
  free(node->name);
  free(node); // expected-error {{'node->next' may still own its block when 'node' is released}}
}
static void one_drop(struct node *WEAVEC_OWNED node, int log) {
  if (log)
    one_drop(node, 0);
  else
    one_free(node);
}
void lose(struct list *l) {
  struct node *first = l->head;
  l->head = NULL;
  if (first != NULL)
    one_drop(first, 1);
}
