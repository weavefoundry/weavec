// RFC 0061 amendment 3: a block that a struct value takes into an array is
// kept there. The member is what owns it: nothing releases it here.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c
// RUN: %weavec_cc -O2 -fweavec-safe %t/f.c -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: a bb 5
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// CHECK: char *WEAVEC_OWNED path;
// CHECK: struct entry *WEAVEC_OWNED v;
struct entry {
  char *path;
  long size;
};
struct list {
  struct entry *v;
  size_t n, cap;
};

static int add(struct list *l, const char *path, long size) {
  if (l->n == l->cap) {
    size_t cap = l->cap ? 2 * l->cap : 8;
    struct entry *v = realloc(l->v, cap * sizeof *v);
    if (!v)
      return -1;
    l->v = v;
    l->cap = cap;
  }
  char *copy = strdup(path);
  if (!copy)
    return -1;
  l->v[l->n++] = (struct entry){copy, size};
  // CHECK: (struct entry){copy, size};
  // CHECK-NEXT: //
  // CHECK-NEXT: //
  // CHECK-NEXT: return 0;
  return 0;
}

static int add_named(struct list *l, const char *path, long size) {
  if (l->n == l->cap)
    return -1;
  char *copy = strdup(path);
  if (!copy)
    return -1;
  struct entry made = {.size = size, .path = copy};
  l->v[l->n++] = made;
  return 0;
}

int main(void) {
  struct list l = {0};
  if (add(&l, "a", 2) || add_named(&l, "bb", 3))
    return 1;
  long total = 0;
  for (size_t i = 0; i < l.n; i++) {
    printf("%s ", l.v[i].path);
    total += l.v[i].size;
    free(l.v[i].path);
  }
  free(l.v);
  printf("%ld\n", total);
  return 0;
}
