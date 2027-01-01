// RFC 0043, amendment 312, and RFC 0066, amendment 8: a function that puts a
// node before another one may be given the two that it does not take wherever
// they are: one below the other, or one object twice. Its body is read as if
// they were.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct node {
  struct node *parent, *prev, *WEAVEC_OWNED next, *WEAVEC_OWNED first, *last;
  int key;
};

void before(struct node *WEAVEC_ESCAPES WEAVEC_PRESERVES parent,
            struct node *WEAVEC_ESCAPES WEAVEC_PRESERVES at,
            struct node *WEAVEC_ESCAPES WEAVEC_OWNED n) {
  n->parent = parent;
  n->next = at;
  n->prev = at->prev;
  if (at->prev)
    at->prev->next = n;
  else
    parent->first = n;
  at->prev = n;
}

// `at` goes to a list that its node does not take it from.
void loses(struct node *WEAVEC_ESCAPES WEAVEC_PRESERVES parent,
           struct node *WEAVEC_ESCAPES WEAVEC_PRESERVES at,
           struct node *WEAVEC_ESCAPES WEAVEC_OWNED n) { // expected-error {{'n' is declared WEAVEC_OWNED WEAVEC_ESCAPES, and is not below another parameter on every path when 'loses' returns}} expected-error {{WEAVEC_PRESERVES says that a caller may give 'loses' one object as 'parent' and 'at'}}
  n->next = at; // expected-error {{'n->next' is an owner and 'at' is borrowed for this call}}
  parent->last = n;
} // expected-error {{returning while 'n' may still own its block}}

// What is below `parent` is released, and `at` may be.
void clears(struct node *WEAVEC_PRESERVES parent, struct node *at) {
  struct node *c = parent->first;
  parent->first = NULL;
  while (c) {
    struct node *next = c->next;
    c->next = NULL;
    free(c); // expected-error {{'parent' is WEAVEC_PRESERVES, and 'clears' releases a 'struct node' that 'parent' may own}} expected-error {{'c->first' may still own its block when 'c' is released}}
    c = next;
  }
  at->key = 1;
}
