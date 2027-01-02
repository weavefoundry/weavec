// RFC 0054 amendment 33: container_of from an element of a member that is an
// array, from a member that is nested in the block's type, and through a cast
// to the member's type inside it.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.0
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.2
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.0 | FileCheck %s
// RUN: %t.2 | FileCheck %s
// RUN: %t.full | FileCheck %s
// RUN: not --crash %t.0 wrong 2>&1 | FileCheck %s --check-prefix=WRONG
// RUN: not --crash %t.2 wrong 2>&1 | FileCheck %s --check-prefix=WRONG
// RUN: not --crash %t.full wrong 2>&1 | FileCheck %s --check-prefix=WRONG
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct text {
  size_t length;
  char bytes[];
};
struct link {
  struct link *previous;
};
struct pair {
  struct pair *WEAVEC_OWNED next;
  struct link link;
  struct text key;
};
struct named {
  struct named *next;
  char name[1];
};

static size_t length_of(const char *key) {
  const struct text *text =
      (const struct text *)(key - offsetof(struct text, bytes));
  return text->length;
}
static struct named *named_of(char *name WEAVEC_LIFETIMEBOUND) {
  // WRONG: weavec: bad-cast at {{.*}}cast-container-array.c:[[#@LINE+1]]:{{[0-9]+}}: 0x{{[0-9a-f]+}} is not a 'struct named'
  return (struct named *)((char *)name - offsetof(struct named, name));
}
static struct pair *pair_of(void *link WEAVEC_LIFETIMEBOUND) {
  return (struct pair *)((char *)(struct link *)link -
                         offsetof(struct pair, link));
}

int main(int argc, char **argv) {
  (void)argv;
  struct pair *pair = malloc(sizeof *pair + 6);
  struct named *named = calloc(1, sizeof *named + 5);
  if (pair == NULL || named == NULL)
    abort();
  pair->next = NULL;
  pair->link.previous = NULL;
  pair->key.length = 5;
  memcpy(pair->key.bytes, "hello", 6);
  memcpy(named->name, "abc", 4);
  // CHECK: 5 1 1
  printf("%zu %d %d\n", length_of(pair->key.bytes),
         named_of(named->name) == named, pair_of(&pair->link) == pair);
  if (argc > 1) {
    char *copy = strdup("a string that is in no struct");
    if (copy != NULL)
      printf("%d\n", named_of(copy + 16)->next == NULL);
    free(copy);
  }
  free(pair);
  free(named);
  return 0;
}
