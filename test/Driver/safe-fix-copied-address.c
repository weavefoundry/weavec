// RFC 0061 amendment 41: a pointer whose address a call reads through a 'const
// void *' may be in something else since. That it is not released is an error
// still, and 'weavec fix' does not write the release.
// RUN: rm -rf %t && mkdir -p %t && grep -v 'RUN\|CHECK' %s > %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c
// RUN: cd %t && not %weavec_cc -fweavec-safe -fsyntax-only f.c 2>&1 | FileCheck %s --check-prefix=NOTE
// FIX: with a choice
// NOTE: 's' {{.*}}may still own its block [weavec-safe:owner-leak]
// NOTE: choice:
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct list {
  char items[8 * sizeof(void *)];
  size_t n;
};

static void list_add(struct list *l, const void *item) {
  if (l->n < 8)
    memcpy(l->items + l->n++ * sizeof(void *), item, sizeof(void *));
}

// CHECK-LABEL: static void add_name(
// CHECK-NOT: free(s)
static void add_name(struct list *l, const char *name) {
  char *s = strdup(name);
  if (!s)
    return;
  list_add(l, &s);
}
// CHECK-LABEL: int main(

int main(void) {
  struct list l = {{0}, 0};
  add_name(&l, "hello");
  return (int)l.n - 1;
}
