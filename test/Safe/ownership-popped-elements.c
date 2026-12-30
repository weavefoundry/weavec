// RFC 0043 amendment 248: a function that returns an element of a table, or
// stores it elsewhere, gives it up, with the count lowered in the index or
// beside it. What pointed to the element ends, and the table may be released
// afterwards.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct item {
  char *WEAVEC_OWNED name;
  int count;
};
void item_free(struct item *WEAVEC_OWNED item);
struct items {
  struct item * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) data;
  size_t length, capacity;
};
struct item *WEAVEC_OWNED items_pop(struct items *v) {
  if (v->length == 0)
    return NULL;
  return v->data[--v->length];
}
struct item *WEAVEC_OWNED xpop(struct items *v);
int a1(struct items *v) {
  struct item *p = v->data[v->length - 1];
  if (!p)
    return 0;
  struct item *x = items_pop(v);
  item_free(x);
// expected-error@+1 {{'p' was taken from 'v' before the call to 'items_pop', which may release or replace what 'v' owns [weavec-safe:stale-borrow]}}
  return p->count;
}
int a2(struct items *v) {
  struct item *p = v->data[v->length - 1];
  if (!p)
    return 0;
  item_free(items_pop(v));
// expected-error@+1 {{'p' was taken from 'v' before the call to 'items_pop', which may release or replace what 'v' owns [weavec-safe:stale-borrow]}}
  return p->count;
}
int a3(struct items *v) {
  struct item *p = v->data[v->length - 1];
  if (!p)
    return 0;
  struct item *x = xpop(v);
  item_free(x);
// expected-error@+1 {{'p' was taken from 'v' before the call to 'xpop', which may release or replace what 'v' owns [weavec-safe:stale-borrow]}}
  return p->count;
}
int a4(struct items *v) {
  struct item *p = v->data[v->length - 1];
  if (!p)
    return 0;
  struct item *x = v->data[--v->length];
  item_free(x);
// expected-error@+1 {{'p' points into what 'v->data[...]' owned before it was moved into 'x' [weavec-safe:stale-borrow]}}
  return p->count;
}
struct item *WEAVEC_OWNED pop2(struct items *v) {
  if (!v->length)
    return NULL;
  struct item *t = v->data[--v->length];
  return t;
}
static void give(struct items *v, struct items *o) {
  if (v->length && o->length < o->capacity)
    o->data[o->length++] = v->data[--v->length];
}
int b1(struct items *v) {
  struct item *p = v->data[v->length - 1];
  if (!p)
    return 0;
  struct item *x = pop2(v);
  item_free(x);
// expected-error@+1 {{'p' was taken from 'v' before the call to 'pop2', which may release or replace what 'v' owns [weavec-safe:stale-borrow]}}
  return p->count;
}
int b2(struct items *v, struct items *o) {
  struct item *p = v->data[v->length - 1];
  if (!p)
    return 0;
  give(v, o);
  struct item *x = pop2(o);
  item_free(x);
// expected-error@+1 {{'p' was taken from 'o' before the call to 'pop2', which may release or replace what 'o' owns [weavec-safe:stale-borrow]}}
  return p->count;
}
void c_a1(struct items *v) {
  while (v->length > 0)
    item_free(items_pop(v));
  free(v->data);
  v->data = NULL;
}
void c_a2(struct items *v) {
  while (v->length > 0) {
    struct item *t = items_pop(v);
    item_free(t);
  }
  free(v->data);
  v->data = NULL;
}
void c_a3(struct items *v) {
  while (v->length > 0)
    item_free(xpop(v));
  free(v->data);
  v->data = NULL;
}
void c_a4(struct items *v) {
  struct item *t;
  while ((t = items_pop(v)))
    item_free(t);
  free(v->data);
  v->data = NULL;
}
void c_a5(struct items *v) {
  struct item *t;
  while ((t = xpop(v)))
    item_free(t);
  free(v->data);
  v->data = NULL;
}
void c_a6(struct items *v) {
  while (v->length > 0) {
    v->length--;
    item_free(v->data[v->length]);
  }
  free(v->data);
  v->data = NULL;
}
void c_a7(struct items *v) {
  while (v->length > 0)
    item_free(v->data[--v->length]);
  free(v->data);
  v->data = NULL;
}
void c_a8(struct items *v) {
  for (size_t i = v->length; i-- > 0;)
    item_free(v->data[i]);
  free(v->data);
  v->data = NULL;
}
void t_a1(struct items *v) {
  while (v->length > 0) {
    v->length--;
    free(v->data[v->length]->name);
    free(v->data[v->length]);
  }
  free(v->data);
  v->data = NULL;
}
void t_a2(struct items *v) {
  if (v->length > 0) {
    v->length--;
    item_free(v->data[v->length]);
  }
}
void t_a3(struct items *v) {
  if (v->length > 0) {
    item_free(v->data[v->length - 1]);
    v->length--;
  }
}
void t_a4(struct items *v) {
  if (v->length > 0) {
    v->length--;
    struct item *x = v->data[v->length];
    item_free(x);
  }
}
struct item *WEAVEC_OWNED t_a5(struct items *v) {
  if (v->length == 0)
    return NULL;
  v->length--;
  return v->data[v->length];
}
struct item *WEAVEC_OWNED t_a6(struct items *v) {
  if (v->length == 0)
    return NULL;
  v->length -= 1;
  struct item *x = v->data[v->length];
  return x;
}
struct item *WEAVEC_OWNED t_a7(struct items *v) {
  if (v->length == 0)
    return NULL;
  struct item *x = v->data[v->length - 1];
  v->length--;
  return x;
}
struct item *WEAVEC_OWNED t_a8(struct items *v) {
  if (v->length == 0)
    return NULL;
  size_t n = --v->length;
  return v->data[n];
}
struct item *WEAVEC_OWNED t_a9(struct items *v) {
  if (v->length == 0)
    return NULL;
  size_t n = v->length - 1;
  v->length = n;
  return v->data[n];
}
// expected-error@+1 {{'v->data[v->length]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
struct item *WEAVEC_OWNED t_b2(struct items *v) { return v->data[v->length]; }
struct item *WEAVEC_OWNED t_b4(struct items *v, struct items *o) {
  o->length--;
// expected-error@+1 {{'v->data[v->length]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  return v->data[v->length];
}
void t_c1(struct items *v) {
  while (v->length > 0) {
    v->length--;
    item_free(v->data[v->length]);
  }
  free(v->data);
  v->data = NULL;
}
void t_c2(struct items *v) {
  while (v->length > 0) {
    item_free(v->data[v->length - 1]);
    v->length--;
  }
  free(v->data);
  v->data = NULL;
}
void t_c3(struct items *v) {
  while (v->length) {
    v->length -= 1;
    item_free(v->data[v->length]);
  }
  free(v->data);
  v->data = NULL;
}
void t_c4(struct items *v) {
  for (; v->length > 0; v->length--)
    item_free(v->data[v->length - 1]);
  free(v->data);
  v->data = NULL;
}
int t_c5(struct items *v) {
  struct item *k = v->data[0];
  while (v->length > 0) {
    v->length--;
    item_free(v->data[v->length]);
  }
  free(v->data);
  v->data = NULL;
// expected-error@+1 {{'k' points into what 'v->data' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return k ? k->count : 0;
}
