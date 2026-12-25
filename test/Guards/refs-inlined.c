// RFC 0058 amendment 20 (issue 104), in C: a pointer kept in a member of a
// local struct marks its block though the optimizer makes the struct a value
// of the function: stored by a function that was inlined, returned in a
// struct, or by the function itself (which the rules take as a
// reference, as in any struct).
// RUN: %weavec_cc -O1 -fweavec-safe %s -o %t.1
// RUN: %t.1 | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.2
// RUN: %t.2 | FileCheck %s
// RUN: %weavec_cc -O3 -fweavec-safe %s -o %t.3
// RUN: %t.3 | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: not --crash %t.full 2>&1 | FileCheck %s --check-prefix=FULL
// FULL: weavec: heap-use-after-free at
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct user {
  int id;
};
struct cache {
  const struct user *last;
  int count;
};

static struct user *WEAVEC_OWNED make(int id) {
  struct user *u = malloc(sizeof *u);
  if (u == NULL)
    exit(1);
  u->id = id;
  return u;
}
static void set(struct cache *c, const struct user *WEAVEC_ESCAPES u) {
  c->last = u;
  c->count++;
}
static struct cache wrap(const struct user *WEAVEC_ESCAPES u) {
  return (struct cache){.last = u, .count = 1};
}
static int later(const struct cache *c) {
  int sum = 0;
  for (int id = 1; id < 40; ++id) {
    struct user *WEAVEC_OWNED next = make(id);
    sum += c->last->id;
    if (id == 39)
      printf("%d\n", next->id);
    free(next);
  }
  return sum;
}

int main(void) {
  struct cache by_call = {0}, by_value = {0}, by_store = {0};
  struct user *WEAVEC_OWNED u = make(7);
  set(&by_call, u);
  free(u);
  // CHECK: call 0
  printf("call %d\n", later(&by_call));
  u = make(7);
  by_value = wrap(u);
  free(u);
  // CHECK: value 0
  printf("value %d\n", later(&by_value));
  u = make(7);
  by_store.last = u;
  free(u);
  // CHECK: store 0
  printf("store %d\n", later(&by_store));
  return 0;
}
