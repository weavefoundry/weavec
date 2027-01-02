// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %t/a.c
//
// RFC 0043, amendment 201: a function that takes its table as `const` and returns
// a node of it says so, as one that does not take it so has to.

//--- t.h
#include <stddef.h>
#include <weavec.h>
struct node { struct node *WEAVEC_OWNED next; struct node *up; int key; };
struct table { struct node *WEAVEC_OWNED head; };
struct node *find(const struct table *t, int key);
struct node *find_again(const struct table *t, int key);
struct node *find_marked(const struct table *t WEAVEC_LIFETIMEBOUND, int key);
struct node *find_index(const struct table *t, int n);
struct node *root_of(const struct node *n);
int count(const struct table *t);

//--- a.c
#include "t.h"
// The declaration does not say that the result points into the table.
struct node *find(const struct table *t, int key) {
  struct node *s = t->head;
  while (s && s->key != key)
    s = s->next;
// expected-error@+1 {{what is returned points into what 't' owns, which the declaration of 'find' does not show [weavec-safe:escape]}}
  return s;
}

struct node *find_again(const struct table *t, int key) {
  struct node *s = t->head, *last = NULL;
  for (; s; s = s->next)
    if (s->key == key)
      last = s;
// expected-error@+1 {{what is returned points into what 't' owns, which the declaration of 'find_again' does not show [weavec-safe:escape]}}
  return last;
}

struct node *find_index(const struct table *t, int n) {
  for (struct node *s = t->head; s; s = s->next)
    if (n-- == 0)
// expected-error@+1 {{what is returned points into what 't' owns, which the declaration of 'find_index' does not show [weavec-safe:escape]}}
      return s;
  return NULL;
}

struct node *find_marked(const struct table *t WEAVEC_LIFETIMEBOUND, int key) {
  struct node *s = t->head;
  while (s && s->key != key)
    s = s->next;
  return s;
}

// What a plain member leads to is a reference.
struct node *root_of(const struct node *n) {
  struct node *up = n->up;
  while (up && up->up)
    up = up->up;
  return up;
}

int count(const struct table *t) {
  int n = 0;
  for (struct node *s = t->head; s; s = s->next)
    n++;
  return n;
}
