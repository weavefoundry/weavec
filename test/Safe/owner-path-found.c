// RFC 0043 amendment 45, RFC 0061 amendment 6: what a function finds below its
// parameter is a reference until the parameter is WEAVEC_LIFETIMEBOUND, given to
// a call at once or kept in a local first; then a call that is given it may
// change what the structure owns, which ends the borrows from there.
// RUN: not %weavec_cc -fweavec-safe -fsyntax-only -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct row {
  char *WEAVEC_OWNED name;
};
struct table {
  struct row *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) rows;
  size_t n;
};
static void set(struct row *r, const char *s) {
  free(r->name);
  r->name = strdup(s);
}
static size_t length(const struct row *r) {
  return r->name ? strlen(r->name) : 0;
}

static struct row *find(struct table *t, size_t i) {
  if (i >= t->n)
    return NULL;
  return &t->rows[i];
}
// (Through another function, too.)
static struct row *first(struct table *t) {
  struct row *r = find(t, 0);
  if (r)
    return r;
  return t->n > 1 ? find(t, 1) : NULL;
}
static struct row *at(struct table *t WEAVEC_LIFETIMEBOUND, size_t i) {
  return i < t->n ? &t->rows[i] : NULL;
}

void given(struct table *t) {
  // CHECK: [[@LINE+3]]:9: error: 'find(t, 1)' is a reference, and 'set' may change the owners below what it points to [weavec-safe:owner-path]
  // CHECK: note: fix (likely): declare it 'struct table *t WEAVEC_LIFETIMEBOUND'; every return of 'find' is below 't'
  if (t->n > 1)
    set(find(t, 1), "x");
}
void kept(struct table *t) {
  struct row *r = first(t);
  if (r) {
    // CHECK: [[@LINE+2]]:9: error: 'r' is a reference, and 'set' may change the owners below what it points to [weavec-safe:owner-path]
    // CHECK: note: fix (likely): declare it 'struct table *t WEAVEC_LIFETIMEBOUND'; every return of 'first' is below 't'
    set(r, "x");
    // CHECK: [[@LINE+1]]:10: error: 'r->name' is reached through the reference 'r' and cannot be moved or released from here [weavec-safe:owner-path]
    free(r->name);
    // CHECK: [[@LINE+1]]:8: error: 'r->name' is reached through the reference 'r' and cannot be replaced from here [weavec-safe:owner-path]
    r->name = NULL;
  }
}
void chosen(struct table *t, int last) {
  // CHECK: [[@LINE+1]]:28: error: 'find(t, 1)' is a reference, and 'set' may change the owners below what it points to [weavec-safe:owner-path]
  set(last ? &t->rows[0] : find(t, 1), "x");
}

// CHECK-NOT: error:
size_t read(struct table *t) {
  struct row *r = find(t, 0);
  return length(find(t, 1)) + (r ? length(r) : 0);
}
void marked(struct table *t) {
  set(at(t, 0), "x");
  struct row *r = at(t, 1);
  if (r) {
    set(r, "y");
    free(r->name);
    r->name = NULL;
  }
}
// What was read from there before the call may be gone after it.
size_t stale(struct table *t) {
  const char *name = t->rows[0].name;
  set(at(t, 0), "x");
  // CHECK: [[@LINE+1]]:17: error: 'name' was taken from 't' before the call to 'set', which may release or replace what 't' owns [weavec-safe:stale-borrow]
  return strlen(name);
}
size_t stale_choice(struct table *t, int last) {
  const char *name = t->rows[0].name;
  set(last ? at(t, 1) : &t->rows[0], "x");
  // CHECK: [[@LINE+1]]:17: error: 'name' was taken from 't' before the call to 'set', which may release or replace what 't' owns [weavec-safe:stale-borrow]
  return strlen(name);
}
// CHECK: 7 errors generated
