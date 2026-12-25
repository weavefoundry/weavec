// RFC 0043 amendment 39: a function of the file that changes no owner below a
// parameter, itself or through what it calls, is called as one whose
// parameter points to `const`.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// expected-note@* 0+ {{}}
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct target {
  char *WEAVEC_OWNED name;
  struct target **WEAVEC_OWNED deps;
  struct target *WEAVEC_OWNED next;
  size_t ndeps;
  int state, finish;
};

void outside(struct target *t);

// It marks what it visits.
static bool visit(struct target *t) {
  if (t->state)
    return t->state == 2;
  t->state = 1;
  for (size_t i = 0; i < t->ndeps; i++) {
    if (!visit(t->deps[i]))
      return false;
    if (t->deps[i]->finish > t->finish)
      t->finish = t->deps[i]->finish;
  }
  t->finish++;
  t->state = 2;
  return true;
}

// One calls the other.
static int odd(struct target *t, int n);
static int even(struct target *t, int n) {
  t->state = n;
  return n == 0 ? 1 : odd(t->deps[0], n - 1);
}
static int odd(struct target *t, int n) {
  return n == 0 ? 0 : even(t->deps[0], n - 1);
}
int parity(struct target *t) { return even(t->deps[0], 7); }

// Only the first parameter's owners change.
static bool add(struct target *t, struct target *WEAVEC_ESCAPES dep) {
  struct target **deps = realloc(t->deps, (t->ndeps + 1) * sizeof *deps);
  if (!deps)
    return false;
  t->deps = deps;
  t->deps[t->ndeps++] = dep;
  return true;
}
bool second(struct target *t, struct target *of) {
  return add(t, of->deps[0]);
}
bool first(struct target *WEAVEC_ESCAPES t, struct target *of) {
  return add(of->deps[0], t); // expected-error {{'of->deps[0]' is a reference, and 'add' may change the owners below what it points to [weavec-safe:owner-path]}}
}

// A borrow lives on past a call that changes nothing.
size_t name_length(struct target *t) {
  const char *name = t->name;
  visit(t);
  return name ? strlen(name) : 0;
}

static void rename_to(struct target *t, const char *name) {
  free(t->name);
  t->name = strdup(name);
}
size_t name_after(struct target *t) {
  const char *name = t->name;
  rename_to(t, "x");
  return name ? strlen(name) : 0; // expected-error {{'name' was taken from 't' before the call to 'rename_to'}}
}

// However the change is written.
static void by_local(struct target *t) {
  struct target *it = t->next;
  if (it)
    rename_to(it, "y");
}
static void by_link(struct target *t) {
  struct target *WEAVEC_OWNED *link = &t->next;
  struct target *n = *link;
  if (!n)
    return;
  *link = n->next;
  n->next = NULL;
  free(n->name);
  free(n->deps);
  free(n);
}
static void by_context(void *context) {
  struct target *t = context;
  rename_to(t, "z");
}
static void by_callback(struct target *t, void (*then)(struct target *)) {
  then(t);
}
static void by_clearing(struct target *t) {
  free(t->name);
  free(t->deps);
  struct target *next = t->next;
  t->next = NULL;
  *t = (struct target){0};
  t->next = next;
}
static void by_other(struct target *t) { outside(t); }
static struct target *WEAVEC_OWNED all;
static void by_global(struct target *t) {
  t->state = 1;
  if (all)
    rename_to(all, "w");
}

int calls(struct target *t, int which) {
  struct target *d = t->deps[0];
  switch (which) {
  case 0:
    by_local(d); // expected-error {{weavec-safe:owner-path}}
    break;
  case 1:
    by_link(d); // expected-error {{weavec-safe:owner-path}}
    break;
  case 2:
    by_callback(d, outside); // expected-error {{weavec-safe:owner-path}}
    break;
  case 3:
    by_clearing(d); // expected-error {{weavec-safe:owner-path}}
    break;
  case 4:
    by_other(d); // expected-error {{weavec-safe:owner-path}}
    break;
  case 5:
    by_global(d); // expected-error {{weavec-safe:owner-path}}
    break;
  default:
    by_context(t);
  }
  return visit(d);
}
