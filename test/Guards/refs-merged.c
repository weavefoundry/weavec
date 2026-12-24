// RFC 0058 amendment 19: the optimizer merges two accesses into one with
// both accesses' facts. A load of a reference (whose copy makes no mark)
// merged with a load of an owner's link is not a copied reference: the
// store of what it loaded marks. Two loads of references still make none.
// RUN: %weavec_cc -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --check-prefix=IR
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  long value;
  long pad;
};
struct holder {
  struct node *WEAVEC_OWNED owned;
  struct node *ref;
};
struct cursor {
  struct node *current;
};

// IR-LABEL: define {{.*}} @choose.weavec.safe(
// IR: store i8 1, ptr
// IR: ret void
__attribute__((noinline)) void choose(struct cursor *cursor, const struct holder *a,
                                      const struct holder *b, int other) {
  if (other)
    cursor->current = a->ref;
  else
    cursor->current = b->owned;
}

// IR-LABEL: define {{.*}} @copies.weavec.safe(
// IR-NOT: store i8 1, ptr
// IR: ret void
__attribute__((noinline)) void copies(struct cursor *cursor, const struct holder *a,
                                      const struct holder *b, int other) {
  if (other)
    cursor->current = a->ref;
  else
    cursor->current = b->ref;
}

__attribute__((noinline)) static void replace(struct holder *holder, long value) {
  free(holder->owned);
  holder->owned = calloc(1, sizeof(struct node));
  if (holder->owned == NULL)
    exit(1);
  holder->owned->value = value;
}

__attribute__((noinline)) static long value(const struct cursor *cursor) {
  return cursor->current->value;
}

int main(int argc, char **argv) {
  (void)argv;
  struct holder a = {0};
  struct holder b = {0};
  struct cursor cursor = {0};
  replace(&b, 3);
  choose(&cursor, &a, &b, argc > 1);
  replace(&b, 5); // (Allocates the new node after it releases the old.)
  replace(&b, 77);
  // CHECK: value 0
  printf("value %ld\n", value(&cursor));
  copies(&cursor, &a, &b, 0);
  free(b.owned);
  return 0;
}
