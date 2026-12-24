// RFC 0058 §1, amendment 19: a mark anywhere in a block's slot counts. A
// `realloc` that shrinks an array in its slot leaves a reference into the
// tail it dropped; the release of the smaller array still finds the block
// referenced, and the next array of its type is another block.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct item {
  long key;
  long value;
};
struct list {
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) items;
  size_t count;
};
struct cursor {
  struct item *at; // a reference
};

__attribute__((noinline)) static void make(struct list *list, size_t count) {
  free(list->items);
  list->items = calloc(count, sizeof(struct item));
  list->count = list->items != NULL ? count : 0;
}

__attribute__((noinline)) static void fit(struct list *list, size_t count) {
  struct item *fitted = realloc(list->items, count * sizeof(struct item));
  if (fitted == NULL)
    exit(1);
  list->items = fitted;
  list->count = count;
}

__attribute__((noinline)) static void drop(struct list *list) {
  free(list->items);
  list->items = NULL;
  list->count = 0;
}

__attribute__((noinline)) static long value(const struct cursor *cursor) {
  return cursor->at->value;
}

int main(void) {
  struct list list = {0};
  struct cursor cursor = {0};
  // 1264 and 1040 bytes are of one size class.
  make(&list, 79);
  cursor.at = &list.items[75];
  fit(&list, 65);
  drop(&list);
  make(&list, 79);
  list.items[75].value = 77;
  // CHECK: same element 0, value 0
  printf("same element %d, value %ld\n", cursor.at == &list.items[75], value(&cursor));
  free(list.items);
  return 0;
}
