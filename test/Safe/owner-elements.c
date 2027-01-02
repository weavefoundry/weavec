// RFC 0043 amendment 23: what a pointer points to are owners where it goes and
// where it comes from, or in neither; a local that does not say is what it is
// given.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct entry { int id; };
struct table { struct entry *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) all; struct entry **some; int n; };

void drop(struct entry *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) list, int n);
void clear(struct entry *WEAVEC_OWNED *WEAVEC_COUNTED_BY(n) list, int n);
void replace(struct entry **WEAVEC_COUNTED_BY(n) list, int n);
int count(struct entry *const *WEAVEC_COUNTED_BY(n) list, int n);
void any(const void *p);
struct entry **WEAVEC_OWNED refs(void);
struct entry *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(2) owners(void);
struct entry *find(int id);

void argument(void) {
  struct entry **p = refs();
  if (p)
    drop(p, 1); // expected-error {{parameter 1 of 'drop' points to owners, and what 'p' points to are references: whatever they point to would have two owners [weavec-safe:owner-source]}}
}
void initializer(void) {
  struct entry *WEAVEC_OWNED *p = refs(); // expected-error {{'p' points to owners, and what 'refs()' points to are references}}
  if (p)
    free(p);
}
void into_field(struct table *t, struct table *u) {
  t->some = u->all; // expected-error {{'u->all' points to owners and 't->some' does not say so: one could be overwritten through it [weavec-safe:owner-source]}}
}
struct entry *WEAVEC_OWNED *returned(struct table *t) {
  return t->some; // expected-error {{the result of 'returned' points to owners, and what 't->some' points to are references}}
}
void a_branch(struct table *t, int k) {
  clear(k ? t->all : t->some, 0); // expected-error {{parameter 1 of 'clear' points to owners, and what 't->some' points to are references}}
}
void in_an_array(void) {
  struct entry *two[2] = {find(1), find(2)};
  clear(two, 2); // expected-error {{parameter 1 of 'clear' points to owners, and what 'two' points to are references}}
}
void overwritten(struct table *t) {
  replace(t->all, t->n); // expected-error {{'t->all' points to owners and parameter 1 of 'replace' does not say so}}
}
void cast_away(struct entry **p) {
  clear((struct entry *WEAVEC_OWNED *)p, 0); // expected-error {{what '(struct entry *WEAVEC_OWNED *)p' points to are references}}
}

// Reading them, and through 'const' or 'void'.
int reads(struct table *t) {
  any(t->all);
  return count(t->all, t->n) + count(t->some, 1);
}
// A local that does not say is what it is given, so that what it does to them
// is checked.
void taken_from(struct table *t) {
  struct entry **list = t->all;
  for (int i = 0; i < t->n; ++i) {
    free(list[i]);
    list[i] = NULL;
  }
  clear(list, t->n);
}
void a_reference_among_them(struct table *t) {
  struct entry **list = t->all;
  if (t->n > 0)
    list[0] = find(3); // expected-error {{'list[0]' is an owner and}}
}
void a_copy_of_a_local(struct table *t) {
  struct entry **a = t->all, **b;
  b = a;
  if (t->n > 0)
    b[0] = find(3); // expected-error {{'b[0]' is an owner and}}
}
// One that is given both is neither.
void both(struct table *t, int k) {
  struct entry **list = t->all;
  if (k)
    list = t->some; // expected-error {{'list' points to owners, and what 't->some' points to are references}}
  if (list)
    any(list);
}
// What is allocated is what the local says.
struct entry *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) made(int n) {
  struct entry *WEAVEC_OWNED *all = calloc((size_t)n, sizeof *all);
  if (all != NULL && n > 0)
    all[0] = calloc(1, sizeof *all[0]);
  return all;
}
