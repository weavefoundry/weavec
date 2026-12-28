// RFC 0043 amendment 90: a function may return the address of a pointer in
// memory, a link that its caller reads and assigns, if its declaration says
// that an owner is there and what it is below.
// RUN: %weavec_cc -fsyntax-only -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -O2 -DRUN %s -o %t && %t | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

struct entry {
  struct entry *WEAVEC_OWNED next;
  int key;
  char *WEAVEC_OWNED value;
};
struct table {
  struct entry *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(size) slots;
  size_t size;
};

static struct entry *WEAVEC_OWNED *
find(const struct table *t WEAVEC_LIFETIMEBOUND, int key) {
  struct entry **link = &t->slots[(size_t)key % t->size];
  while (*link && (*link)->key != key)
    link = &(*link)->next;
  return link;
}
static int put(struct table *t, int key, const char *value) {
  struct entry **link = find(t, key);
  struct entry *e = *link;
  char *copy = strdup(value);
  if (!copy)
    return -1;
  if (e) {
    free(e->value);
    e->value = copy;
    return 0;
  }
  e = calloc(1, sizeof *e);
  if (!e) {
    free(copy);
    return -1;
  }
  e->key = key;
  e->value = copy;
  *link = e;
  return 1;
}
static const char *get(const struct table *t, int key) {
  struct entry *e = *find(t, key);
  return e ? e->value : "none";
}
static int drop(struct table *t, int key) {
  struct entry **link = find(t, key);
  struct entry *e = *link;
  if (!e)
    return 0;
  *link = e->next;
  free(e->value);
  free(e);
  return 1;
}
static void clear(struct table *t) {
  for (size_t i = 0; i < t->size; i++)
    for (struct entry *e = t->slots[i], *next; e; e = next) {
      next = e->next;
      free(e->value);
      free(e);
    }
  free(t->slots);
  t->slots = NULL;
  t->size = 0;
}
int main(void) {
  struct table t = {calloc(4, sizeof *t.slots), 4};
  if (!t.slots)
    return 1;
  for (int i = 0; i < 12; i++)
    put(&t, i, i % 2 ? "odd" : "even");
  put(&t, 5, "five");
  // CHECK: five even none 1 0
  printf("%s %s %s ", get(&t, 5), get(&t, 8), get(&t, 40));
  printf("%d", drop(&t, 9));
  printf(" %d\n", drop(&t, 9));
  // CHECK-NEXT: odd none
  printf("%s %s\n", get(&t, 1), get(&t, 9));
  clear(&t);
}

#ifndef RUN
void change(struct table *t);
// The declaration does not say it all.
struct entry **unsaid(struct entry *e, int key) {
  return e->key == key ? NULL : &e->next; // expected-error {{'&e->next' points to owners and the result of 'unsaid' does not say so: one could be overwritten through it [weavec-safe:owner-source]}}
}
struct entry **kept(struct entry *e, int key) {
  struct entry **link = &e->next;
  while (*link && (*link)->key != key)
    link = &(*link)->next;
  return link; // expected-error {{'link' points to owners and the result of 'kept' does not say so: one could be overwritten through it [weavec-safe:owner-source]}}
}
struct entry *WEAVEC_OWNED *WEAVEC_OWNED *
counted(struct table *t WEAVEC_LIFETIMEBOUND) {
  return &t->slots; // expected-error {{the address of a pointer field cannot leave a safe function [weavec-safe:field-address]}}
}
// The link ends with what it is in.
int late(struct table *t) {
  struct entry **link = find(t, 1);
  change(t);
  return *link != NULL; // expected-error {{'link' was taken from 't' before the call to 'change', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
}
void lost(struct table *t) {
  struct entry **link = find(t, 1);
  struct entry *e = *link; // expected-error {{'*link' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  if (!e)
    return;
  free(e->value);
  e->value = NULL;
  free(e); // expected-error {{'e->next' may still own its block when 'e' is released [weavec-safe:owner-leak]}}
}
#endif
