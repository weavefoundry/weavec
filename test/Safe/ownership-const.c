// RFC 0043 amendment 53: a caller goes by a parameter's 'const': what a
// function reached through it, it does not give to one that changes owners. A
// 'void *' says nothing, and a call through one is a call that may change.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note -Wno-incompatible-pointer-types-discards-qualifiers %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  int value;
};
struct list {
  struct node *WEAVEC_OWNED head;
  const char *title;
  int length;
};
void clear(struct list *l);
void cut(struct node *n);
void replace(struct node *WEAVEC_OWNED *at, struct node *WEAVEC_OWNED n);
void count(int *length);

// What the owner of the list may do.
void owner_clears(struct list *l) {
  clear(l);
  if (l->head)
    cut(l->head);
  replace(&l->head, NULL);
}

void drops_const(const struct list *l) {
  clear(l); // expected-error {{'l' is reached through a pointer to const, and 'clear' may change the owners below what it points to [weavec-safe:owner-path]}}
}
void casts_const(const struct list *l) {
  clear((struct list *)l); // expected-error {{owner-path}}
}
void goes_on(const struct list *l) {
  if (l->head)
    cut(l->head); // expected-error {{'l->head' is reached through a pointer to const, and 'cut' may change the owners below what it points to [weavec-safe:owner-path]}}
}
void gives_the_place(const struct list *l) {
  replace(&l->head, NULL); // expected-error {{'&l->head' is reached through a pointer to const, and 'replace' may change}}
}
void through_a_local(const struct list *l) {
  struct list *m = l; // expected-error {{'l' points to const, and 'm' would let the owners below it change [weavec-safe:owner-path]}}
  clear(m);
}
void through_a_void(const struct list *l) {
  void *p = (void *)l; // expected-error {{'(void *)l' points to const, and 'p' would let the owners below it change [weavec-safe:owner-path]}}
  clear(p);
}
void through_two_voids(const void *context) {
  void *p = (void *)context; // expected-error {{'(void *)context' points to const, and 'p' would let the owners below it change}}
  struct list *l = p;
  clear(l);
}
void only_read(const struct list *l) {
  const void *p = l;
  const struct list *back = p;
  (void)back;
}
void from_a_void(const void *context) {
  struct list *l = (void *)context; // expected-error {{'(void *)context' points to const, and 'l' would let the owners below it change}}
  clear(l);
}

// A function that finds something gives it as its caller has it, one of the
// file that changes no owner is as good as 'const', and a number is no owner.
struct node *find(const struct list *l WEAVEC_LIFETIMEBOUND, int value) {
  for (const struct node *n = l->head; n; n = n->next)
    if (n->value == value)
      return (struct node *)n;
  return NULL;
}
void cut_found(struct list *l) {
  struct node *n = find(l, 3);
  if (n)
    cut(n);
}
void cut_found_const(const struct list *l) {
  struct node *n = find(l, 3); // expected-error {{'find' returns a pointer to what 'l' points to, which is const, and the owners below it could change through it [weavec-safe:owner-path]}}
  if (n)
    cut(n);
}
static int visit(struct node *n) { return ++n->value; }
int visits(const struct list *l) { return l->head ? visit(l->head) : 0; }
void counts(struct list *l) { count(&l->length); }
void copies(const struct list *l, struct list *to) {
  memcpy(&to->length, &l->length, sizeof to->length);
  to->title = l->title;
}
// Its own block, whatever it says of it.
void node_free(const struct node *WEAVEC_OWNED n) {
  if (n)
    free((void *)n); // expected-error {{'n->next' may still own its block when 'n' is released}}
}

// Through a 'void *'.
void run(void (*then)(void *), void *context);
static void clear_context(void *context) {
  struct list *l = context;
  clear(l);
}
static void print_context(void *context) {
  const struct list *l = context;
  printf("%d\n", l->length);
}
void step(void *context);
int borrow_over_a_context(struct list *l) {
  struct node *first = l->head;
  if (!first)
    return 0;
  clear_context(l);
  return first->value; // expected-error {{'first' was taken from 'l' before the call to 'clear_context', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
}
int borrow_over_a_call(struct list *l) {
  struct node *first = l->head;
  if (!first)
    return 0;
  run(step, l);
  return first->value; // expected-error {{'first' was taken from 'l' before the call to 'run'}}
}
int borrow_over_a_reader(struct list *l) {
  struct node *first = l->head;
  if (!first)
    return 0;
  print_context(l);
  return first->value;
}
