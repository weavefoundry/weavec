// RFC 0058 amendment 19: a vector whose lanes are not words holds no
// pointer. On arm64 a structure of float vectors is passed, and returned,
// as an array of vectors; without optimization its store into a local whose
// address is kept was traced as an aggregate that may carry a pointer, and
// a mark was made of each float lane (an invalid cast). Vectors of words
// are judged still.
// RUN: %weavec_cc -O0 -S -emit-llvm %s -o - | FileCheck %s
// RUN: %weavec_cc -O0 -c %s -o /dev/null
// RUN: %weavec_cc -O2 -c %s -o /dev/null
#include <stdint.h>

typedef float floats __attribute__((vector_size(16)));
typedef uint64_t words __attribute__((vector_size(16)));

struct pair {
  floats a;
  floats b;
};

void use(const struct pair *value);
struct pair make(void);

// CHECK-LABEL: define {{.*}} @given(
// CHECK-NOT: store i8 1, ptr
// CHECK: ret void
void given(struct pair value) { use(&value); }

// CHECK-LABEL: define {{.*}} @returned(
// CHECK-NOT: store i8 1, ptr
// CHECK: ret void
void returned(void) {
  struct pair value = make();
  use(&value);
}

// CHECK-LABEL: define {{.*}} @carried(
// CHECK: store i8 1, ptr
// CHECK: ret void
void carried(words *to, words value) { *to = value; }
