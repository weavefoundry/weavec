// RFC 0058 amendment 24: a struct that is written as a literal, or copied from
// a local, stores each of its members where it is copied to: its owners' links,
// which mark nothing, and its references, which do.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t && %t | FileCheck %s --check-prefix=RUNS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct value {
  int number;
};

struct pair {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED key;
  struct value *WEAVEC_OWNED value;
};

struct noted {
  struct value *WEAVEC_OWNED value;
  const struct value *like; // a reference
};

struct table {
  struct pair *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) pairs;
  size_t count, capacity;
};

// CHECK-LABEL: define {{.*}} @add.weavec.safe(
// CHECK-NOT: store i8 1
// CHECK: ret
__attribute__((noinline)) int
add(struct table *t, const char *WEAVEC_NULL_TERMINATED key,
    struct value *WEAVEC_OWNED value) {
  char *copy = strdup(key);
  if (!copy || t->count == t->capacity) {
    free(copy);
    free(value);
    return 0;
  }
  t->pairs[t->count++] = (struct pair){copy, value};
  return 1;
}

// CHECK-LABEL: define {{.*}} @note.weavec.safe(
// CHECK: store i8 1, ptr
// CHECK-NOT: store i8 1
// CHECK: ret void
__attribute__((noinline)) void note(struct noted *n,
                                    struct value *WEAVEC_OWNED value,
                                    const struct value *WEAVEC_ESCAPES like) {
  free(n->value);
  struct noted made = {.value = value, .like = like};
  *n = made;
}

int main(void) {
  struct table t = {0};
  t.pairs = calloc(4, sizeof *t.pairs);
  if (!t.pairs)
    return 1;
  t.capacity = 4;
  for (int i = 0; i < 4; i++) {
    struct value *v = malloc(sizeof *v);
    if (v)
      v->number = i;
    add(&t, i % 2 ? "odd" : "even", v);
  }
  struct noted n = {0};
  note(&n, malloc(sizeof(struct value)), t.pairs[2].value);
  // RUNS: odd 3, like 2
  printf("%s %d, like %d\n", t.pairs[3].key, t.pairs[3].value->number,
         n.like->number);
  for (size_t i = 0; i < t.count; i++) {
    free(t.pairs[i].key);
    free(t.pairs[i].value);
  }
  free(t.pairs);
  // The block of the third value is not another object's yet.
  struct value *other = malloc(sizeof *other);
  if (other)
    other->number = 7;
  // RUNS-NEXT: like 0
  printf("like %d\n", n.like->number);
  free(other);
  free(n.value);
}
