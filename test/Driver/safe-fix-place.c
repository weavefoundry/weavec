// RFC 0061 amendment 8: an annotation at the wrong side of its name, which Clang
// rejects, is moved before `weavec fix` reads the rules' errors; and a release is
// not written after a struct literal that keeps the block.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c
// RUN: %weavec_cc -O2 -fweavec-safe %t/f.c -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// FIX: 2 annotations moved to the side of the name it is for
// FIX: errors before, 0 after
// OUT: {{^}}2 b{{$}}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct item {
  char *name;
  int size;
};
struct list {
  struct item *items;
  int count;
};

// CHECK: {{^}}static void list_free(struct list *WEAVEC_DROPS l) {
static void list_free(struct list *l WEAVEC_DROPS) {
  for (int i = 0; i < l->count; i++)
    free(l->items[i].name);
  free(l->items);
  l->items = NULL;
  l->count = 0;
}
// CHECK: {{^}}static const char *name_of(const struct item *item WEAVEC_LIFETIMEBOUND) {
static const char *name_of(const struct item *WEAVEC_LIFETIMEBOUND item) {
  return item->name;
}
// CHECK-LABEL: static int add(
static int add(struct list *l, const char *name) {
  struct item *items =
      realloc(l->items, (size_t)(l->count + 1) * sizeof *items);
  if (!items)
    return -1;
  l->items = items;
  char *copy = strdup(name);
  if (!copy)
    return -1;
  // CHECK: {{^}}  l->items[l->count++] = (struct item){copy, 1};
  // CHECK-NEXT: {{^}}  return 0;
  l->items[l->count++] = (struct item){copy, 1};
  return 0;
}

int main(void) {
  struct list l = {0};
  if (add(&l, "a") || add(&l, "b"))
    abort();
  printf("%d %s\n", l.count, name_of(&l.items[1]));
  list_free(&l);
  return 0;
}
