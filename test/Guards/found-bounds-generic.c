// RFC 0056 amendment 50: bytes written through a member that is `void *`, whose
// count is a product: the runtime says what is there.
// RUN: %weavec_cc -O2 %s -o %t && %t
// RUN: not --crash %t past 2>&1 | FileCheck %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

struct vec {
  void *WEAVEC_OWNED data;
  size_t size, count, capacity;
};
static int reserve(struct vec *v, size_t capacity) {
  void *data = realloc(v->data, capacity * v->size);
  if (!data)
    return -1;
  v->data = data;
  v->capacity = capacity;
  return 0;
}
static int by_int(const void *a, const void *b) {
  int x = *(const int *)a, y = *(const int *)b;
  return (x > y) - (x < y);
}
static void sort(struct vec *v) {
  // CHECK: weavec: {{.*}} at {{.*}}found-bounds-generic.c:[[#@LINE+1]]:
  qsort(v->data, v->count, v->size, by_int);
}

int main(int argc, char **argv) {
  struct vec v = {.size = sizeof(int)};
  if (reserve(&v, 8) != 0)
    return 1;
  memset(v.data, 0, v.capacity * v.size);
  for (int i = 0; i < 8; i++) {
    int n = 8 - i;
    memcpy((char *)v.data + v.count++ * v.size, &n, sizeof n);
  }
  if (argc > 1)
    v.count = 100;
  sort(&v);
  int first = 0;
  memcpy(&first, v.data, sizeof first);
  free(v.data);
  v.data = NULL;
  return first - 1;
}
