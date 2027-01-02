// RFC 0043 amendment 327: nodes are taken out of a list, and released, until
// a certain one is the first: that one is not in what goes.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct W {
  struct W *WEAVEC_OWNED prev;
  int k;
} W;
typedef struct {
  W *WEAVEC_OWNED dict;
} V;
void word_free(W *WEAVEC_OWNED w);
static W *lookup(V *v, int k) {
  for (W *w = v->dict; w; w = w->prev)
    if (w->k == k)
      return w;
  return NULL;
}
void forget(V *vm, int k) {
  W *w = lookup(vm, k);
  if (!w)
    return;
  while (vm->dict != w) {
    W *top = vm->dict;
    vm->dict = top->prev;
    top->prev = NULL;
    word_free(top);
  }
  vm->dict = w->prev;
  w->prev = NULL;
  word_free(w);
}
void unwind(V *vm, int k) {
  W *w = vm->dict;
  while (w && w->k != k)
    w = w->prev;
  if (!w)
    return;
  while (vm->dict != w) {
    W *top = vm->dict;
    vm->dict = top->prev;
    top->prev = NULL;
    word_free(top);
  }
}
void drop_before(V *vm, W *w) {
  while (vm->dict && vm->dict != w) {
    W *top = vm->dict;
    vm->dict = top->prev;
    top->prev = NULL;
    word_free(top);
  }
  if (vm->dict)
    vm->dict->k++;
}
void drop_assigned(V *vm, int k) {
  W *w = lookup(vm, k);
  if (!w)
    return;
  W *top;
  while ((top = vm->dict) != w) {
    vm->dict = top->prev;
    top->prev = NULL;
    word_free(top);
  }
  w->k++;
}
void drop_by_for(V *vm, int k) {
  W *w = lookup(vm, k);
  if (!w)
    return;
  for (W *top = vm->dict; top != w; top = vm->dict) {
    vm->dict = top->prev;
    top->prev = NULL;
    word_free(top);
  }
  w->k++;
}
/* Errors: it may be in the node that is released. */
void drop_all(V *vm, int k) {
  W *w = lookup(vm, k);
  if (!w)
    return;
  while (vm->dict) {
    W *top = vm->dict;
    vm->dict = top->prev;
    top->prev = NULL;
    word_free(top);
  }
// expected-error@+1 {{'w' points into what 'top' owned before it was moved to 'word_free' [weavec-safe:stale-borrow]}}
  w->k++;
}
void drop_two(V *vm, int k) {
  W *w = lookup(vm, k);
  if (!w)
    return;
  while (vm->dict != w) {
    W *top = vm->dict;
    vm->dict = top->prev;
    top->prev = NULL;
    word_free(top);
    top = vm->dict;
    vm->dict = top->prev;
    top->prev = NULL;
    word_free(top);
// expected-error@+1 {{'w' points into what 'top' owned before it was moved to 'word_free' [weavec-safe:stale-borrow]}}
    w->k++;
  }
}
typedef struct T {
  struct T *WEAVEC_OWNED next;
  struct T *WEAVEC_OWNED kid;
  int k;
} T;
typedef struct {
  T *WEAVEC_OWNED first;
} L;
void tree_free(T *WEAVEC_OWNED t);
/* `t` may be below a `kid`. */
void maybe_a_kid(L *l, T *t) {
  T *found = NULL;
  for (T *e = l->first; e; e = e->next)
    if (e == t || e->kid == t)
      found = t;
  T *w = l->first;
  while (w && w->k != 3)
    w = w->k > 3 ? w->next : w->kid;
  if (!w)
    return;
// expected-error@+1 {{'w' points into what 'top' owned before it was moved to 'tree_free' [weavec-safe:stale-borrow]}}
  while (l->first != w) {
    T *top = l->first;
    if (!top)
      break;
    l->first = top->next;
    top->next = NULL;
    tree_free(top);
  }
  w->k++;
  (void)found;
}
/* The comparison is of another place, or is over. */
void another_list(V *vm, V *other, int k) {
  W *w = lookup(vm, k);
  if (!w || other->dict == w)
    return;
  W *top = vm->dict;
  vm->dict = top->prev;
  top->prev = NULL;
  word_free(top);
// expected-error@+1 {{'w' points into what 'top' owned before it was moved to 'word_free' [weavec-safe:stale-borrow]}}
  w->k++;
}
void front(V *vm, int k);
void called_between(V *vm, int k) {
  W *w = lookup(vm, k);
  if (!w || vm->dict == w)
    return;
  front(vm, k);
  W *top = vm->dict;
  vm->dict = top->prev;
  top->prev = NULL;
  word_free(top);
// expected-error@+1 {{'w' was taken from 'vm' before the call to 'front', which may release or replace what 'vm' owns [weavec-safe:stale-borrow]}}
  w->k++;
}
/* Another node goes to the front between. */
void released_in_place(V *vm, int k) {
  W *w = lookup(vm, k);
  if (!w || vm->dict == w)
    return;
  W *rest = w->prev;
  w->prev = NULL;
  word_free(vm->dict);
  vm->dict = rest;
// expected-error@+1 {{'w' points into what 'vm->dict' owned before it was moved to 'word_free' [weavec-safe:stale-borrow]}}
  w->k++;
}
void dropped_thrice(V *vm, W *WEAVEC_OWNED n, int k) {
  W *w = lookup(vm, k);
  if (!w || vm->dict == w) {
    word_free(n);
    return;
  }
  n->prev = vm->dict;
  vm->dict = n;
  W *top = vm->dict;
  vm->dict = top->prev;
  top->prev = NULL;
  word_free(top);
  w->k++;
  top = vm->dict;
  vm->dict = top->prev;
  top->prev = NULL;
  word_free(top);
  w->k++;
  top = vm->dict;
  if (!top)
    return;
  vm->dict = top->prev;
  top->prev = NULL;
  word_free(top);
// expected-error@+1 {{'w' points into what 'top' owned before it was moved to 'word_free' [weavec-safe:stale-borrow]}}
  w->k++;
}
