// RFC 0068, amendment 1: a pointer to an object of a WEAVEC_ALIASED struct is a
// reference wherever it is held: no call of the program ends it, and it is
// passed beside the heap that owns it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -DPLAIN %s 2>&1 | FileCheck --check-prefix=NOTE %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

#ifdef PLAIN
#undef WEAVEC_ALIASED
#define WEAVEC_ALIASED
#endif

struct WEAVEC_ALIASED obj {
  int kind;
  bool marked;
  struct obj *WEAVEC_OWNED next;
};
struct env {
  struct obj obj; // which makes it one, too
  struct env *outer;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
  int value;
};
struct heap {
  struct obj *WEAVEC_OWNED objects;
  struct env *globals;
  long *WEAVEC_OWNED WEAVEC_COUNTED_BY(room) numbers;
  size_t room;
};

void collect(struct heap *h);
struct env *make_env(struct heap *h, struct env *WEAVEC_ESCAPES outer);
void define(struct heap *h, struct env *scope, int value);
void add(struct obj *into, struct obj *what);
void take(struct heap *h, struct env *WEAVEC_OWNED e);

// Used after calls that may release it, and given with the heap.
int nested(struct heap *h, struct env *WEAVEC_ESCAPES scope) {
  struct env *inner = make_env(h, scope);
  define(h, inner, 1);
  define(h, scope, 2);
  collect(h);
  inner->value += scope->value;
  return inner->value;
}
struct env *found(struct heap *h) {
  struct env *all = h->globals;
  collect(h);
  return all;
}

// In one file, where it is seen that the heap owns it.
static struct env *made(struct heap *h, int value) {
  struct env *e = calloc(1, sizeof *e);
  if (e == NULL)
    abort();
  e->value = value;
  e->obj.next = h->objects;
  h->objects = &e->obj;
  return e;
}
static void bump(struct heap *h, struct env *e) {
  collect(h);
  e->value++;
}
int seen(struct heap *h) {
  struct env *a = made(h, 1);
  struct env *b = made(h, 2);
  bump(h, a);
  bump(h, b);
  return a->value + b->value;
}

// In a local struct, and after the block was given away.
struct pair {
  struct env *WEAVEC_BORROWED one, *WEAVEC_BORROWED two;
};
int held(struct heap *h) {
  struct pair p = {make_env(h, NULL), make_env(h, NULL)};
  define(h, p.one, 1);
  return p.one->value + p.two->value;
}
int given(struct heap *h) {
  struct env *WEAVEC_OWNED e = calloc(1, sizeof *e);
  if (e == NULL)
    return 0;
  struct env *same = e;
  take(h, e);
  return same->value;
}

// One with itself, and with one that owns it.
void both(struct obj *a) {
  add(a, a);
  if (a->next)
    add(a, a->next);
}

// What it owns is followed as before.
void text(struct heap *h, struct env *e) {
  const char *WEAVEC_NULL_TERMINATED name = e->name;
  if (name)
    puts(name);
  define(h, e, 1);
  if (name)
    puts(name); // expected-error {{'name' was taken from 'e' before the call to 'define', which may release or replace what 'e' owns [weavec-safe:stale-borrow]}}
}
// So is what the heap owns that is no object.
void numbers(struct heap *h, struct env *e) {
  if (h->room == 0)
    return;
  long *first = &h->numbers[0];
  define(h, e, 1);
  *first = 1; // expected-error {{'first' was taken from 'h' before the call to 'define', which may release or replace what 'h' owns [weavec-safe:stale-borrow]}}
}

// What the function itself releases, it does not use afterwards.
int own(void) {
  struct env *WEAVEC_OWNED e = calloc(1, sizeof *e);
  if (e == NULL)
    return 0;
  struct env *same = e;
  free(e);
  return same->value; // expected-error {{'same' points into what 'e' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}

// Two parameters may refer to one object: an owner is cleared at once.
int twice(struct env *a, struct env *b) {
  free(a->name); // expected-error {{'a->name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  const int length = b->name != NULL;
  a->name = NULL;
  return length;
}
void once(struct env *a) {
  free(a->name);
  a->name = NULL;
}

// NOTE: error: 'a' and 'h' overlap, and 'bump' may change owners through argument 1 [weavec-safe:call-alias]
// NOTE: note: pass only the pointer the callee changes, or, if 'bump' changes no owner through argument 1, make that parameter 'const'; or, if other objects keep pointers to one, as in a collected heap or a tree, declare 'struct WEAVEC_ALIASED obj': no call ends a pointer to one then, and it reads zeros once the object was released
