// C23's `free_sized` and `free_aligned_sized` (this declares them, as an older
// C library does not): the runtime releases the block, whether the C library
// has the functions, and safe code takes them for what `free` is.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s --check-prefix=RIGHT
// RUN: %weavec_cc -std=gnu17 -O2 -DGUARDED %s -o %t.g
// RUN: %t.g | FileCheck %s --check-prefix=RIGHT
// RUN: not --crash %t.g twice 2>&1 | FileCheck %s --check-prefix=TWICE
// RUN: not --crash %t.g after 2>&1 | FileCheck %s --check-prefix=AFTER
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -DWRONG %s 2>&1 | FileCheck %s --check-prefix=WRONG
// RUN: not --crash %t.g size 2>&1 | FileCheck %s --check-prefix=SIZE
// RIGHT: 10
// TWICE: weavec: double-free at {{.*}}free-sized.c:
// AFTER: weavec: heap-use-after-free at {{.*}}free-sized.c:
// SIZE: weavec: alloc-release-mismatch at {{.*}}free-sized.c:
// WRONG: error: 'p' is used after it was released by 'free_sized' [weavec-safe:owner-moved]

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

void free_sized(void *block, size_t size);
void free_aligned_sized(void *block, size_t alignment, size_t size);

struct Item {
  int id;
  char *WEAVEC_OWNED name;
};

static int items(int count) {
  int sum = 0;
  for (int i = 0; i < count; ++i) {
    struct Item *item = malloc(sizeof *item);
    if (item == NULL)
      return -1;
    item->id = i;
    item->name = strdup("name");
    sum += item->id;
    free_sized(item->name, sizeof "name");
    free_sized(item, sizeof *item);
  }
  return sum;
}

int main(int argc, char **argv) {
  void *aligned = aligned_alloc(64, 128);
  void *none = malloc(0);
  (void)argv;
  free_aligned_sized(aligned, 64, 128);
  free_sized(none, 0);
  free_sized(NULL, 4);
  printf("%d\n", items(5));
#ifdef GUARDED
  if (argc > 1) {
    char *volatile p = malloc(16);
    free_sized(p, strcmp(argv[1], "size") == 0 ? 15 : 16);
    if (strcmp(argv[1], "twice") == 0)
      free_sized(p, 16);
    return p[1];
  }
#endif
  return 0;
}

#ifdef WRONG
char wrong(void) {
  char *p = strdup("wrong");
  if (p == NULL)
    return 0;
  free_sized(p, 6);
  return *p;
}
#endif
