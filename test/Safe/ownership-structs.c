// RFC 0043 §2 and its amendment 18: a struct that holds owners is moved
// wherever it is copied: assigned, initialized, passed and returned by value,
// and put in a compound literal, from a place the function names or not.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data;
  size_t len, cap;
};
struct item {
  char *WEAVEC_OWNED name;
  int v;
};
struct two { struct vec a, b; };
struct pair { char *WEAVEC_OWNED a, *WEAVEC_OWNED b; };
struct items {
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  size_t len, cap;
};
void vec_drop(struct vec *WEAVEC_DROPS v);
void item_drop(struct item *WEAVEC_DROPS it);
void vec_take(struct vec v);
struct vec vec_make(void);
size_t vec_sum(const struct vec *v);

// By value: the callee's.
void passed(struct vec v) { vec_take(v); }
void passed_twice(struct vec v) {
  vec_take(v);
  vec_take(v); // expected-error {{'v' is copied while 'v.data' was moved out of it and not assigned [weavec-safe:owner-moved]}}
}
void passed_and_freed(struct vec v) {
  vec_take(v);
  free(v.data); // expected-error {{'v.data' is used after it was moved to 'vec_take' [weavec-safe:owner-moved]}}
}
void both_ways(struct vec v) {
  struct two t = {v, v}; // expected-error {{'v' is copied while 'v.data' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  vec_drop(&t.a);
  vec_drop(&t.b);
}
void copied_twice(struct vec v) {
  struct vec a = v;
  struct vec b = v; // expected-error {{'v' is copied while 'v.data' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  vec_take(a);
  vec_take(b);
}
void temporary(void) {
  vec_take(vec_make());
  vec_make(); // expected-error {{the result of 'vec_make' holds owners and is not kept [weavec-safe:owner-leak]}}
}

// Returned.
struct vec given(struct two *t) {
  struct vec v = t->a;
  t->a = (struct vec){0};
  return v;
}
struct vec left_behind(struct two *t) {
  return t->a; // expected-error {{'t->a.data' is left moved when 'left_behind' returns [weavec-safe:owner-moved]}}
}

// Initializers and compound literals take the owners they are given.
struct vec literal(int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  return (struct vec){.data = p, .cap = n};
}
struct two nested(struct vec a, int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  struct two t = {.a = a, .b = {.data = p, .cap = n}};
  return t;
}
void literal_used_after(struct item *it, char *WEAVEC_OWNED name) {
  free(it->name);
  *it = (struct item){name, 1};
  free(name); // expected-error {{'name' is given up again after it was moved into '*it' [weavec-safe:owner-moved]}}
}
void literal_over(struct item *it, char *WEAVEC_OWNED name) {
  it->v += 1;
  if (it->name)
    it->name[0] = 0;
  *it = (struct item){name, 1}; // expected-error {{'it->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
}
void rewrapped(struct item *it) {
  *it = (struct item){.name = it->name, .v = 2};
}
void given_twice(struct pair *p, char *WEAVEC_OWNED s) {
  free(p->a);
  free(p->b);
  *p = (struct pair){s, s}; // expected-error {{'s' is used after it was moved into '*p' [weavec-safe:owner-moved]}}
}
void borrowed_in(struct pair *p, const char *s) {
  free(p->a);
  free(p->b);
  *p = (struct pair){.a = "x"}; // expected-error {{'a' is an owner and a string literal is not a heap block [weavec-safe:owner-source]}}
  (void)s;
}
size_t borrowed_by_address(int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  size_t sum = vec_sum(&(struct vec){.data = p, .cap = n});
  free(p); // expected-error {{'p' is used after it was moved [weavec-safe:owner-moved]}}
  return sum;
}
void elements(char *WEAVEC_OWNED s) {
  char *WEAVEC_OWNED two[2] = {s, s}; // expected-error {{'s' is used after it was moved into 'two' [weavec-safe:owner-moved]}}
  free(two[0]);
  two[0] = NULL;
}
struct vec either(struct vec a, struct vec b, int c) {
  struct vec r = c ? a : b;
  free(a.data); // expected-error {{'a.data' is used after it may have been moved into 'r' [weavec-safe:owner-moved]}}
  free(b.data); // expected-error {{'b.data' is used after it may have been moved into 'r' [weavec-safe:owner-moved]}}
  return r;
}

// The state goes with the struct.
int state_moves(int c) {
  struct vec v = {0};
  struct vec w = v;
  if (c)
    w = vec_make();
  vec_take(w);
  return c;
}

// owner-slot: a place the function does not name gives its owners up only if
// the statements that follow assign it, before anything can read it.
void element(struct items *l, size_t i) {
  struct item it = l->at[i]; // expected-error {{the owners in 'l->at[i]' are moved out and it still holds them [weavec-safe:owner-slot]}}
  item_drop(&it);
}
// CHECK: error: the owners in 'l->at[i]' are moved out and it still holds them [weavec-safe:owner-slot]
// CHECK: note: fix (certain): write 'l->at[i] = (struct item){0};' next, or another of its elements to swap them
struct item element_taken(struct items *l, size_t i) {
  struct item it = l->at[i];
  l->at[i] = (struct item){0};
  return it;
}
struct item element_cleared(struct items *l, size_t i) {
  struct item it = l->at[i];
  l->at[i].v = 0;
  l->at[i].name = NULL;
  return it;
}
struct item element_filled(struct items *l, size_t i) {
  struct item it = l->at[i];
  memset(&l->at[i], 0, sizeof l->at[i]);
  return it;
}
void half_cleared(struct pair *WEAVEC_COUNTED_BY(n) p, size_t n, struct pair *WEAVEC_DROPS out) {
  free(out->a);
  free(out->b);
  *out = p[n - 1]; // expected-error {{the owners in 'p[n - 1]' are moved out and it still holds them [weavec-safe:owner-slot]}}
  p[n - 1].a = NULL;
  free(out->a);
  free(out->b);
  *out = (struct pair){0};
}
void swapped(struct items *l, size_t i, size_t j) {
  struct item t = l->at[i];
  l->at[i] = l->at[j];
  l->at[j] = t;
}
void removed(struct items *l, size_t i) {
  item_drop(&l->at[i]);
  l->at[i] = l->at[--l->len];
  l->at[l->len] = (struct item){0};
}
void shifted(struct items *l, size_t i) {
  item_drop(&l->at[i]);
  for (; i + 1 < l->len; i++)
    l->at[i] = l->at[i + 1]; // expected-error {{the owners in 'l->at[i + 1]' are moved out and it still holds them [weavec-safe:owner-slot]}}
}
struct vec global_vec;
struct vec global_taken(void) {
  struct vec v = global_vec;
  global_vec = (struct vec){0};
  return v;
}
struct vec global_copied(void) {
  return global_vec; // expected-error {{the owners in 'global_vec' are moved out and it still holds them [weavec-safe:owner-slot]}}
}

// A run that releases and clears a struct's owners, one after another.
void run(struct pair *WEAVEC_COUNTED_BY(n) p, size_t n, size_t i) {
  free(p[i].a);
  free(p[i].b);
  p[i].a = NULL;
  p[i].b = NULL;
}
void run_moves(struct pair *WEAVEC_COUNTED_BY(n) p, size_t n, size_t i) {
  free(p[i].a); // expected-error {{'p[i].a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  i++;
  p[i].a = NULL;
}
void run_reads(struct pair *WEAVEC_COUNTED_BY(n) p, size_t n, size_t i, size_t j) {
  free(p[i].a); // expected-error {{'p[i].a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(p[j].a); // expected-error {{'p[j].a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  p[i].a = NULL;
  p[j].a = NULL;
}
// (One of the program's that is given only text may read more through a global:
// the slot is null while it runs. RFC 0043, amendment 234.)
void released(const char *WEAVEC_NULL_TERMINATED what);
void run_calls(struct pair *WEAVEC_COUNTED_BY(n) p, size_t n, size_t i) {
  free(p[i].a);
  released("a");
  p[i].a = NULL;
}
void changed(struct pair *p);
void run_gives(struct pair *WEAVEC_COUNTED_BY(n) p, size_t n, size_t i) {
  free(p[i].a); // expected-error {{'p[i].a' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  changed(p);
  p[i].a = NULL;
}
// (A library function that is given only text reads nothing else.)
void run_prints(struct pair *WEAVEC_COUNTED_BY(n) p, size_t n, size_t i) {
  free(p[i].a);
  puts("released");
  p[i].a = NULL;
}

// Issue 112: the copy is seen whoever released what was there.
static void item_clear(struct item *WEAVEC_DROPS it) {
  free(it->name);
  it->name = NULL;
}
void put(struct two *t, struct item *to, struct item *from) {
  (void)t;
  item_clear(to);
  *to = *from;
} // expected-error {{'from->name' is left moved when 'put' returns [weavec-safe:owner-moved]}}

// A fixed array of owners moves with its struct.
struct fixed { char *WEAVEC_OWNED s[2]; };
// CHECK: error: 'from->s' is left moved when 'fixed_copy' returns [weavec-safe:owner-moved]
// CHECK: assign it before returning: '*from = (struct fixed){0};'
void fixed_copy(struct fixed *to, struct fixed *from) {
  *to = *from;
} // expected-error {{'from->s' is left moved when 'fixed_copy' returns [weavec-safe:owner-moved]}}
void fixed_move(struct fixed *to, struct fixed *from) {
  *to = *from;
  *from = (struct fixed){0};
}

// A place the function cannot follow does not take an owner. (What a call
// returns is followed as a local that is given it: amendment 127.)
struct item *item_at(struct items *l, size_t i);
struct item *item_of(struct items *l WEAVEC_LIFETIMEBOUND, size_t i);
void unknown(struct items *l, char *WEAVEC_OWNED s) {
  (l->len ? item_at(l, 0) : item_at(l, 1))->name = s; // expected-error {{takes an owner, and this function does not know what owns it [weavec-safe:owner-path]}}
  free(s); // (Whether 's' was given up is that error's.)
}
void through(struct items *l, char *WEAVEC_OWNED s) {
  item_at(l, 0)->name = s;
  free(s); // expected-error {{'s' is given up again after it was moved into 'item_at(l, 0)->name' [weavec-safe:owner-moved]}}
}
void known(struct items *l, char *WEAVEC_OWNED s) {
  struct item *it = item_of(l, 0);
  free(it->name);
  it->name = s;
}
struct item *item_in(const struct items *l WEAVEC_LIFETIMEBOUND, size_t i);
void through_const(const struct items *l) {
  struct item *it = item_in(l, 0); // expected-error {{'item_in' returns a pointer to what 'l' points to, which is const, and the owners below it could change through it [weavec-safe:owner-path]}}
  free(it->name);
  it->name = NULL;
}
int find_ends(struct items *l) {
  struct item *it = item_in(l, 0);
  item_drop(l->at);
  return it->v;
}
int find_ends_name(struct items *l) {
  struct item *it = item_in(l, 0);
  const char *name = it->name;
  item_drop(l->at);
  return name != NULL ? name[0] : 0; // expected-error {{stale-borrow}}
}
struct item unknown_copy(struct items *l) {
  return *item_at(l, 0); // expected-error {{copying '*item_at(l, 0)' moves its owners, and this function does not know what owns it [weavec-safe:owner-source]}}
}

// `a = b = f()`: 'b' takes the block, and gives it to 'a'.
void chained(struct pair *p, char *WEAVEC_OWNED s) {
  free(p->a);
  free(p->b);
  p->a = p->b = s;
} // expected-error {{'p->b' is left moved when 'chained' returns [weavec-safe:owner-moved]}}
char comma(void) {
  char *p = strdup("x");
  char *q = (puts("y"), p);
  free(p);
  return q ? q[0] : 0; // expected-error {{'q' points into what 'p' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
