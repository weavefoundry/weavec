// RFC 0049 amendment 23: the owner a macro declares is written in the macro.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/vec.c && cd %t
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec fix vec.c -- -std=gnu17 | FileCheck %s
// RUN: FileCheck %s --check-prefix=FIXED < %t/vec.c
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe %t/vec.c -o %t/vec && %t/vec
// CHECK: errors before, 0 after
#include <stdlib.h>
#define VEC(T)                                                                 \
  struct {                                                                     \
    T *data;                                                                   \
    size_t len, cap;                                                           \
  }
// FIXED: #define VEC(T)
// FIXED: {{^}}    T *WEAVEC_OWNED data;
#define vec_push(v, x)                                                         \
  do {                                                                         \
    if ((v)->len == (v)->cap) {                                                \
      size_t cap_ = (v)->cap ? (v)->cap * 2 : 4;                               \
      void *grown_ = realloc((v)->data, cap_ * sizeof *(v)->data);             \
      if (!grown_)                                                             \
        abort();                                                               \
      (v)->data = grown_;                                                      \
      (v)->cap = cap_;                                                         \
    }                                                                          \
    (v)->data[(v)->len++] = (x);                                               \
  } while (0)

typedef VEC(int) Ints;
typedef VEC(double) Reals;

int main(void) {
  Ints ints = {0};
  Reals reals = {0};
  for (int i = 0; i < 20; i++) {
    vec_push(&ints, i);
    vec_push(&reals, i / 2.0);
  }
  int good = ints.data[19] == 19 && reals.data[3] == 1.5;
  free(ints.data);
  free(reals.data);
  return !good;
}
