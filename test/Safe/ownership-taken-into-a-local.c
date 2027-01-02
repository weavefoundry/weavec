// A node that a function takes into a local through its address, and
// releases, or returns (RFC 0043, amendment 359).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct type {
  struct type *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
};
struct module {
  struct type *WEAVEC_OWNED types;
};
static void moves(struct module *m, struct type * WEAVEC_OWNED * to) {
  struct type *t = m->types;
  if (t) {
    m->types = t->next;
    t->next = NULL;
    *to = t;
  }
}
static struct type *WEAVEC_OWNED taken(struct module *m) {
  struct type *first = NULL;
  moves(m, &first);
  return first;
}
static void drops(struct module *m) {
  struct type *first = NULL;
  moves(m, &first);
  if (first) {
    free(first->name);
// expected-error@+1 {{'first->next' may still own its block when 'first' is released [weavec-safe:owner-leak]}}
    free(first);
  }
}
static void drops2(struct module *m) {
  struct type *first = taken(m);
  if (first) {
    free(first->name);
// expected-error@+1 {{'first->next' may still own its block when 'first' is released [weavec-safe:owner-leak]}}
    free(first);
  }
}
char a1(struct module *m) {
  struct type *t = m->types;
  drops(m);
// expected-error@+1 {{'t' was taken from 'm' before the call to 'drops', which may release or replace what 'm' owns [weavec-safe:stale-borrow]}}
  return t ? t->name[0] : 0;
}
char a2(struct module *m) {
  struct type *t = m->types;
  drops2(m);
// expected-error@+1 {{'t' was taken from 'm' before the call to 'drops2', which may release or replace what 'm' owns [weavec-safe:stale-borrow]}}
  return t ? t->name[0] : 0;
}
char a3(struct module *m) {
  struct type *t = m->types;
  struct type *o = taken(m);
  if (o) {
    free(o->name);
// expected-error@+1 {{'o->next' may still own its block when 'o' is released [weavec-safe:owner-leak]}}
    free(o);
  }
// expected-error@+1 {{'t' points into what 'o' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return t ? t->name[0] : 0;
}
char a4(struct module *m) {
  struct type *t = m->types;
  struct type *o = taken(m);
  char c = t ? t->name[0] : 0;
  if (o) {
    free(o->name);
// expected-error@+1 {{'o->next' may still own its block when 'o' is released [weavec-safe:owner-leak]}}
    free(o);
  }
  return c;
}
