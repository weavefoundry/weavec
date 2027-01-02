// RFC 0043 amendment 23: a function takes and returns owners as the type of the
// function pointer it is given to says. To C the two types are one.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct entry { int id; };
void entry_free(struct entry *WEAVEC_OWNED e);
int entry_id(const struct entry *e);
struct entry *WEAVEC_OWNED entry_new(void);
struct entry *entry_find(void);
void drop(struct entry *WEAVEC_OWNED *WEAVEC_COUNTED_BY(n) list, int n);

struct ops {
  struct entry *WEAVEC_OWNED (*make)(void);
  int (*id)(const struct entry *);
  void (*done)(struct entry *WEAVEC_OWNED);
};
struct loose { void (*done)(struct entry *); };

const struct ops ops = {entry_new, entry_id, entry_free};
const struct ops wrong = {
    entry_find, // expected-error {{'entry_find' does not return an owner, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
    entry_id,
    &entry_free,
};
const struct loose table[2] = {{0}, {.done = entry_free}}; // expected-error {{'entry_free' takes an owner as parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}

void run(void) {
  struct entry *e = ops.make();
  if (e != NULL && ops.id(e) != 0)
    e->id = 0;
  ops.done(e);
}
void twice(void) {
  struct entry *e = ops.make();
  ops.done(e);
  ops.done(e); // expected-error {{'e' is used after it was moved to 'ops.done'}}
}
void each(struct entry *e, void (*f)(struct entry *)) { f(e); }
void argument(struct entry *e) {
  each(e, entry_free); // expected-error {{'entry_free' takes an owner as parameter 1}}
}
void local(struct entry *e, int k) {
  void (*f)(struct entry *) = k ? 0 : entry_free; // expected-error {{'entry_free' takes an owner as parameter 1}}
  if (f)
    f(e);
}
void library(void *p) {
  void (*owns)(void *WEAVEC_OWNED) = free;
  void (*f)(void *) = free; // expected-error {{'free' takes an owner as parameter 1}}
  owns(NULL);
  f(p);
}
void assigned(struct loose *l, void (*done)(struct entry *WEAVEC_OWNED)) {
  l->done = done; // expected-error {{'done' takes an owner as parameter 1}}
}
void elements(void) {
  void (*f)(struct entry **WEAVEC_COUNTED_BY(n), int n) = drop; // expected-error {{'drop' differs in the owners that parameter 1 points to}}
  f(NULL, 0);
}
