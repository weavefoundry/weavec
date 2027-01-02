// RFC 0063: a program whose functions take or leave blocks by their results
// runs with no leak and no second release, in each mode.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O1 -fweavec-safe -fweavec-safe-checks=full %s -o %t && %t | FileCheck %s
// CHECK: added 4, refused 6
// CHECK-NEXT: read 5, failed 5
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct item {
  char *WEAVEC_OWNED name;
  struct item *WEAVEC_OWNED next;
};
struct list {
  struct item *WEAVEC_OWNED head;
  int count;
};

__attribute__((noinline)) int
list_add(struct list *l, struct item *WEAVEC_OWNED_IF(return == 0) it) {
  if (l->count == 4)
    return -1;
  it->next = l->head;
  l->head = it;
  l->count++;
  return 0;
}
__attribute__((noinline)) char *
name_of(int i, char *WEAVEC_OWNED_IF(return != NULL) *out) {
  if (i % 2)
    return NULL;
  char *made = malloc(16);
  if (!made)
    return NULL;
  strcpy(made, "even");
  *out = made;
  return "ok";
}
static void item_free(struct item *WEAVEC_OWNED it) {
  if (!it)
    return;
  free(it->name);
  free(it);
}

int main(void) {
  struct list l = {0};
  int refused = 0;
  for (int i = 0; i < 10; ++i) {
    struct item *it = calloc(1, sizeof *it);
    if (!it)
      abort();
    it->name = strdup("name");
    if (list_add(&l, it) != 0) {
      item_free(it);
      ++refused;
    }
  }
  printf("added %d, refused %d\n", l.count, refused);
  int got = 0;
  for (int i = 0; i < 10; ++i) {
    char *name = NULL;
    if (!name_of(i, &name))
      continue;
    if (name && name[0] == 'e')
      ++got;
    free(name);
  }
  printf("read %d, failed %d\n", got, 10 - got);
  while (l.head) {
    struct item *it = l.head;
    l.head = it->next;
    it->next = NULL;
    item_free(it);
  }
  return 0;
}
