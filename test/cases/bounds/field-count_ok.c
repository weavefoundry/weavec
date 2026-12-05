// RFC 0056 §3: the twin of field-count.c: the index is inside the block.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct list { int *items; size_t used; size_t room; };

__attribute__((noinline)) int item(const struct list *list, size_t i) {
  return list->items[i];
}

WEAVEC_GUARDED int main(void) {
  struct list list = {calloc(4, sizeof(int)), 4, 4};
  if (list.items == NULL)
    return 1;
  printf("%d\n", item(&list, list.used - 1));
  free(list.items);
  return 0;
}
