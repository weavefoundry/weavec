// RFC 0056 §3: a struct's pointer field with no declaration, indexed by a count
// the caller got wrong: the bound is the block the field points to.
// FLAGS: -O2 -fweavec-safe
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct list { int *items; size_t used; size_t room; };

__attribute__((noinline)) int item(const struct list *list, size_t i) {
  return list->items[i]; // TRAP: pointer-out-of-bounds
}

WEAVEC_GUARDED int main(void) {
  struct list list = {calloc(4, sizeof(int)), 4, 4};
  if (list.items == NULL)
    return 1;
  printf("%d\n", item(&list, list.used));
  free(list.items);
  return 0;
}
