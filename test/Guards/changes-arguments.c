// RFC 0062 §3: two arguments of which one may lead to what the other's function
// changes: what the call releases of that type waits for a sweep.
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=bounds %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
WEAVEC_SAFE_FILE;

struct user {
  int id;
  int admin;
};
struct table {
  struct user *WEAVEC_OWNED current;
};
struct ctx {
  struct table *t;
};
#define OUT_OF_LINE __attribute__((noinline))

OUT_OF_LINE static struct user *WEAVEC_OWNED make(int id, int admin) {
  struct user *u = calloc(1, sizeof *u);
  if (!u)
    abort();
  u->id = id;
  u->admin = admin;
  return u;
}
OUT_OF_LINE static void login(struct table *t, int id, int admin) {
  free(t->current);
  t->current = NULL;
  t->current = make(id, admin);
}
OUT_OF_LINE static void print(const char *what, const struct user *u) {
  printf("%s: %d %d\n", what, u->id, u->admin);
}

// The rules read this one as if its parameters were apart, which its callers
// are to see to.
OUT_OF_LINE static void replace(struct table *t, const struct user *u) {
  login(t, 2, 1);
  print("replace", u);
}
OUT_OF_LINE static void given(const struct ctx *c, struct table *t) {
  if (c->t->current)
    // CHECK: replace: 0 0
    replace(t, c->t->current);
}
// Within a call within the call.
OUT_OF_LINE static void deeper(struct table *t, const struct user *u) {
  replace(t, u);
}
OUT_OF_LINE static void given_deeper(const struct ctx *c, struct table *t) {
  if (c->t->current)
    // CHECK: replace: 0 0
    deeper(t, c->t->current);
}
int main(void) {
  struct table t = {.current = make(1, 0)};
  struct ctx c = {.t = &t};
  given(&c, &t);
  given_deeper(&c, &t);
  // (And after it, blocks are reused at once.)
  login(&t, 3, 0);
  const struct user *before = t.current;
  // CHECK: after: 3 0
  if (before)
    print("after", before);
  free(t.current);
  return 0;
}
