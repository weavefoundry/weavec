// RFC 0062 §4: a global changed by its name, by a function called while what it
// owns is borrowed: what that function releases of the type waits for a sweep,
// and nothing else does.
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=bounds %s -o %t
// RUN: %t 0 | FileCheck %s --check-prefix=PARAMETER
// RUN: %t 1 | FileCheck %s --check-prefix=PLACE
// RUN: %t 2 | FileCheck %s --check-prefix=TAKEN
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t
// RUN: %t 0 | FileCheck %s --check-prefix=PARAMETER
// RUN: %t 1 | FileCheck %s --check-prefix=PLACE
// RUN: %t 2 | FileCheck %s --check-prefix=TAKEN
// RUN: env WEAVEC_RT_STATS=1 %t 0 2>&1 | FileCheck %s --check-prefix=FOUND
// RUN: env WEAVEC_RT_STATS=1 %t 3 2>&1 | FileCheck %s --check-prefix=NONE
// FOUND: 1 typed releases that a caller's borrow may see
// NONE: 0 typed releases that a caller's borrow may see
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

static struct table global;

OUT_OF_LINE static void reset(void) { login(&global, 2, 1); }
OUT_OF_LINE static void take(void) {
  struct user *u = global.current;
  global.current = NULL;
  free(u);
  global.current = make(3, 1);
}

OUT_OF_LINE static void parameter(const struct table *t) {
  const struct user *u = t->current;
  if (!u)
    return;
  reset();
  // PARAMETER: parameter: 0 0
  print("parameter", u);
}
OUT_OF_LINE static void place(void) {
  const struct user *u = global.current;
  if (!u)
    return;
  reset();
  // PLACE: place: 0 0
  print("place", u);
}
OUT_OF_LINE static void taken(const struct table *t) {
  const struct user *u = t->current;
  if (!u)
    return;
  take();
  // TAKEN: taken: 0 0
  print("taken", u);
}
OUT_OF_LINE static void none(void) {
  reset();
  global.current->id = 9;
  global.current->admin = 0;
  if (global.current)
    print("none", global.current);
}
int main(int argc, char **argv) {
  global.current = make(1, 0);
  switch (argc > 1 ? atoi(argv[1]) : 0) {
  case 0:
    parameter(&global);
    break;
  case 1:
    place();
    break;
  case 2:
    taken(&global);
    break;
  default:
    none();
  }
  free(global.current);
  global.current = NULL;
  return 0;
}
