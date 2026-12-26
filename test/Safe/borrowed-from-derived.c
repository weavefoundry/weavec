// RFC 0062, amendment 5: what a pointer to a struct points to may be a part of
// a larger one, if the file converts between them. A function that releases it
// by its first member's type, or that is given that, ends what was borrowed
// from the rest of it, and what the larger struct owns.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct node { int kind; };
struct span { int first, last; };
struct leaf { int value; };
struct call {
  struct node node;
  struct span span;
  struct leaf *WEAVEC_OWNED leaf;
};
struct plain { int number; };
struct tree { struct node *WEAVEC_OWNED root; struct plain *WEAVEC_OWNED plain; };

static void drop(struct tree *t) {
  free(t->root); // (Its leaf is another function's to release.)
  t->root = NULL;
}

int part_of_the_whole(struct tree *t) {
  struct call *call = (struct call *)t->root;
  struct span *span = &call->span;
  drop(t);
  return span->first; // expected-error {{'span' was taken from 't' before the call to 'drop', which may release or replace what 't' owns}}
}

// (No node is a part of a `plain`.)
int another_block(struct tree *t) {
  struct plain *plain = t->plain;
  drop(t);
  return plain ? plain->number : 0;
}

static void trim(struct node *n) {
  struct call *call = (struct call *)n;
  free(call->leaf);
  call->leaf = NULL;
}

int owned_by_the_whole(struct node *n) {
  struct call *call = (struct call *)n;
  struct leaf *leaf = call->leaf;
  trim(n);
  return leaf ? leaf->value : 0; // expected-error {{'leaf' was taken from 'n' before the call to 'trim', which may release or replace what 'n' owns}}
}

static int kind_of(struct node *n) { return n->kind; }

int read_in_between(struct node *n) {
  struct call *call = (struct call *)n;
  struct leaf *leaf = call->leaf;
  int kind = kind_of(n);
  return leaf ? leaf->value : kind;
}

// What only the file that defines an accessor converts.
struct item { int id; };
struct text { int length; };
struct text *text_of(struct item *i WEAVEC_LIFETIMEBOUND);
struct list { struct item *WEAVEC_OWNED item; };

static void clear(struct list *l) {
  free(l->item);
  l->item = NULL;
}

int from_an_accessor(struct list *l) {
  struct text *text = text_of(l->item);
  clear(l);
  return text->length; // expected-error {{'text' was taken from 'l' before the call to 'clear', which may release or replace what 'l' owns}}
}
