// RFC 0043 amendment 142: a node passed beside the list it is in, to a function
// that uses it as a reference.
// RUN: %weavec_cc -fweavec-safe -fsyntax-only -Xclang -verify %s
// RUN: %weavec_cc -fweavec-safe -DRUN %s -o %t && %t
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
// Before `at`, or at the end.
static void insert(struct list *l, struct node *at,
                   struct node *WEAVEC_OWNED n) {
  struct node *prev = at ? at->prev : l->tail;
  n->prev = prev;
  if (at)
    at->prev = n;
  else
    l->tail = n;
  if (prev) {
    n->next = prev->next;
    prev->next = n;
  } else {
    n->next = l->head;
    l->head = n;
  }
}
void push_front(struct list *l, struct node *WEAVEC_OWNED n) {
  insert(l, l->head, n);
}
void push_back(struct list *l, struct node *WEAVEC_OWNED n) {
  insert(l, NULL, n);
}
static struct node *WEAVEC_OWNED make(int v) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->v = v;
  return n;
}

#ifndef RUN
// Reads the node's link through the list, too.
static void insert_after(struct list *l, struct node *at,
                         struct node *WEAVEC_OWNED n) {
  if (at->next || l->head == NULL)
    abort();
  at->next = n;
  if (l->head->next)
    l->head->next->prev = l->head;
}
void append(struct list *l, struct node *WEAVEC_OWNED n) {
  if (l->head)
    insert_after(l, l->head, n); // expected-error {{'l' and 'l->head' overlap, and 'insert_after' may change owners through argument 2 [weavec-safe:call-alias]}} expected-note {{let 'insert_after' only compare 'l->head' with the links from the head on}} expected-note {{explains this rule}}
  else
    free(n);
}
// Frees a node, which `at` may be.
static int shift(struct list *l, struct node *at) {
  struct node *first = l->head;
  if (first) {
    l->head = first->next;
    if (l->head)
      l->head->prev = NULL;
    free(first);
  }
  return at->v;
}
int first_after(struct list *l) {
  return l->head ? shift(l, l->head) : 0; // expected-error {{'l->head' and 'l' overlap, and 'shift' may change owners through argument 1 [weavec-safe:call-alias]}} expected-note {{let 'shift' only compare}}
}

struct entry {
  struct entry *WEAVEC_OWNED chain;
  int v;
};
struct dict {
  struct entry *WEAVEC_OWNED head;
};
struct entry *find(struct dict *d WEAVEC_LIFETIMEBOUND, int v);
void dict_remove(struct dict *d, const struct entry *e);
void remove_it(struct dict *d, int v) {
  struct entry *e = find(d, v);
  if (e)
    dict_remove(d, e); // expected-error {{'e' and 'd' overlap, and 'dict_remove' may change owners through argument 1 [weavec-safe:call-alias]}} expected-note {{give 'dict_remove' what it looks for by value, a key or an index copied out of 'e' first; or define it 'static' in this file}}
}
#endif

int main(void) {
  struct list l = {0};
  push_front(&l, make(2));
  push_front(&l, make(1));
  push_back(&l, make(3));
  int seen = 0;
  while (l.head) {
    struct node *n = l.head;
    seen = seen * 10 + n->v;
    l.head = n->next;
    free(n);
  }
  return seen == 123 ? 0 : 1;
}
