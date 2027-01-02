// A list that a function builds in a local, through a cursor to its last
// link, is nothing of the function's parameters (RFC 0043, amendment 359).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct type {
  struct type *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
};
struct method {
  struct method *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
  struct type *WEAVEC_OWNED params;
};
struct module {
  struct type *WEAVEC_OWNED types;
  struct method *WEAVEC_OWNED methods;
  int line;
};
static struct type *WEAVEC_OWNED parse(struct module *m, const char *name) {
  struct type *t = calloc(1, sizeof *t);
  if (!t || !(t->name = strdup(name)))
    abort();
  m->line++;
  return t;
}
/* The list is of the function's own until it is returned. */
static struct type *WEAVEC_OWNED parse_all(struct module *m, int n) {
  struct type *first = NULL, **last = &first;
  while (n-- > 0) {
    struct type *t = parse(m, "x");
    *last = t;
    last = &t->next;
  }
  return first;
}
void keeps(struct module *m, int n) {
  struct method *d = calloc(1, sizeof *d);
  if (!d)
    abort();
  d->next = m->methods;
  m->methods = d;
  d->params = parse_all(m, n);
  d->name = strdup("method");
}
/* The cursor may be in the list of the module. */
static void replaces(struct module *m, int n) {
  struct type *first = NULL, **last = &first;
  if (n)
    last = &m->types;
  struct type *old = *last;
  *last = NULL;
  while (old) {
    struct type *next = old->next;
    free(old->name);
    free(old);
    old = next;
  }
  *last = parse(m, "y");
  while (first) {
    struct type *next = first->next;
    free(first->name);
    free(first);
    first = next;
  }
}
char after(struct module *m, int n) {
  struct type *t = m->types;
  replaces(m, n);
// expected-error@+1 {{'t' was taken from 'm' before the call to 'replaces', which may release or replace what 'm' owns [weavec-safe:stale-borrow]}}
  return t ? t->name[0] : 0;
}
/* The cursor goes to another function, which may store there what it finds. */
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
char moved(struct module *m) {
  struct type *t = m->types;
  struct type *other = taken(m);
// expected-error@+1 {{'t' was taken from 'm' before the call to 'taken', which may release or replace what 'm' owns [weavec-safe:stale-borrow]}}
  char c = t ? t->name[0] : 0;
  if (other) {
    free(other->name);
// expected-error@+1 {{'other->next' may still own its block when 'other' is released [weavec-safe:owner-leak]}}
    free(other);
  }
  return c;
}
