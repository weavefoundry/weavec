// RFC 0042 §3, amendment 24: a count that a new struct is given once, apart
// from its pointer, is compared with the pointer's block where it is stored.
// RUN: %weavec_cc -O2 -g -fweavec-safe %s -o %t
// RUN: %t 4 4 | FileCheck %s --check-prefix=OK
// RUN: not --crash %t 4 5 2>&1 | FileCheck %s --check-prefix=AFTER
// RUN: not --crash %t 5 4 x 2>&1 | FileCheck %s --check-prefix=BEFORE
// RUN: %weavec_cc -O0 -g -fweavec-safe %s -o %t0
// RUN: %t0 4 4 | FileCheck %s --check-prefix=OK
// RUN: not --crash %t0 4 5 2>&1 | FileCheck %s --check-prefix=AFTER
// RUN: not --crash %t0 5 4 x 2>&1 | FileCheck %s --check-prefix=BEFORE
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct vec {
  long *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data;
  size_t cap;
};

__attribute__((noinline)) static struct vec *WEAVEC_OWNED
vec_new(size_t room, size_t cap) {
  struct vec *v = malloc(sizeof *v);
  if (!v)
    return NULL;
  v->data = calloc(room, sizeof *v->data);
  if (!v->data) {
    free(v);
    return NULL;
  }
  // AFTER: weavec: heap-buffer-overflow at {{.*}}typed-pair-start.c:[[@LINE+1]]:
  v->cap = cap;
  return v;
}

__attribute__((noinline)) static struct vec vec_make(size_t cap, size_t room) {
  struct vec v = {0};
  v.cap = cap;
  // BEFORE: weavec: bounds-conversion at {{.*}}typed-pair-start.c:[[@LINE+1]]:
  v.data = calloc(room, sizeof *v.data);
  return v;
}

int main(int argc, char **argv) {
  if (argc < 3)
    return 1;
  size_t a = (size_t)atoi(argv[1]), b = (size_t)atoi(argv[2]);
  if (argc > 3) {
    struct vec v = vec_make(a, b);
    printf("%zu\n", v.cap);
    free(v.data);
    return 0;
  }
  struct vec *v = vec_new(a, b);
  if (!v)
    return 1;
  // OK: 4
  printf("%zu\n", v->cap);
  free(v->data);
  free(v);
  return 0;
}
