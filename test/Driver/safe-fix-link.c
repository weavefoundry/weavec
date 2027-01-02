// RFC 0043 amendment 90, RFC 0061: a function that returns the address of a
// link, as plain C has it: the fix says what is there and what it is below.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/table.c
// RUN: cd %t && %weavec fix table.c -- | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/table.c
// RUN: cd %t && %weavec check table.c -- | FileCheck %s --check-prefix=CLEAN
// FIX: 0 after
// CLEAN: no errors
#include <stdlib.h>

struct entry {
  struct entry *next;
  int key;
};
struct table {
  struct entry *slots[8];
  int count;
};

// FIXED: static struct entry *WEAVEC_OWNED *find(struct table *t WEAVEC_LIFETIMEBOUND, int key) {
static struct entry **find(struct table *t, int key) {
  struct entry **link = &t->slots[key & 7];
  while (*link && (*link)->key != key)
    link = &(*link)->next;
  return link;
}
int table_add(struct table *t, int key) {
  struct entry **link = find(t, key);
  if (*link)
    return 0;
  struct entry *e = calloc(1, sizeof *e);
  if (!e)
    return -1;
  e->key = key;
  *link = e;
  t->count++;
  return 1;
}
int table_remove(struct table *t, int key) {
  struct entry **link = find(t, key);
  struct entry *e = *link;
  if (!e)
    return 0;
  *link = e->next;
  free(e);
  t->count--;
  return 1;
}
