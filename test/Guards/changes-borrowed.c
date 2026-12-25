// RFC 0062 §2: a change of an owner that the rules do not follow keeps what is
// borrowed there: a stale borrow reads its own block, zeroed, and never the
// one that was made after it.
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=bounds %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t && not --crash %t 2>&1 | FileCheck %s --check-prefix=FULL
// FULL: weavec: heap-use-after-free
// Held by a struct it reads zeros too; loaded from an array, it is reported.
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=bounds -DHELD %s -o %t && not --crash %t 1 2>&1 | FileCheck %s --check-prefix=LOADED
// RUN: %weavec_cc -O2 -fweavec-safe -DHELD %s -o %t && not --crash %t 1 2>&1 | FileCheck %s --check-prefix=LOADED
// LOADED: weavec: heap-use-after-free
// RUN: %t | FileCheck %s --check-prefix=HELD
// HELD: struct: 0 0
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

// The borrow was read through a reference; the change is below a parameter.
OUT_OF_LINE static void referred(const struct ctx *c, struct table *t) {
  const struct user *u = c->t->current;
  if (!u)
    return;
  login(t, 2, 1);
  // CHECK: referred: 0 0
  print("referred", u);
}
// The other way round.
OUT_OF_LINE static void changed(const struct ctx *c, struct table *t) {
  const struct user *u = t->current;
  if (!u)
    return;
  login(c->t, 3, 1);
  // CHECK: changed: 0 0
  print("changed", u);
}
// In place, with no call.
OUT_OF_LINE static void in_place(const struct ctx *c, struct table *t) {
  const struct user *u = t->current;
  if (!u)
    return;
  free(c->t->current);
  c->t->current = NULL;
  c->t->current = make(4, 1);
  // CHECK: in place: 0 0
  print("in place", u);
}
// Held by a struct and an array.
struct held {
  const struct user *u;
};
OUT_OF_LINE static void held(const struct ctx *c, struct table *t, int array) {
  struct held one = {.u = t->current};
  const struct user *two[1] = {t->current};
  login(c->t, 5, 1);
  if (!array && one.u)
    print("struct", one.u);
  if (array && two[0])
    print("array", two[0]);
}
// Computed before the change, in the same expression.
OUT_OF_LINE static int age(struct table *t) {
  login(t, 6, 1);
  return 1;
}
OUT_OF_LINE static void both(const struct user *u, int n) {
  // CHECK: argument: 0 0
  if (u && n)
    print("argument", u);
}
OUT_OF_LINE static void argument(const struct ctx *c, struct table *t) {
  both(t->current, age(c->t));
}
int main(int argc, char **argv) {
  (void)argv;
  struct table t = {.current = make(1, 0)};
  struct ctx c = {.t = &t};
  referred(&c, &t);
  changed(&c, &t);
  in_place(&c, &t);
#ifdef HELD
  held(&c, &t, argc > 1);
#else
  (void)argc;
#endif
  argument(&c, &t);
  free(t.current);
  return 0;
}
