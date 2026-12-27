// RFC 0056 amendment 65: a string that a struct literal puts into a member
// that says WEAVEC_NULL_TERMINATED is checked to its end, not as one object.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.full
// RUN: %t.fast 2>&1 | FileCheck %s --implicit-check-not=weavec:
// RUN: %t.full 2>&1 | FileCheck %s --implicit-check-not=weavec:
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct entry {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
  bool directory;
};
struct list {
  struct entry items[4];
  int count;
};

static void add(struct list *l, char *WEAVEC_OWNED name, bool directory) {
  l->items[l->count++] = (struct entry){name, directory};
}

int main(void) {
  struct list l = {0};
  add(&l, strdup("src"), true);
  puts(l.items[0].name); // CHECK: src
  free(l.items[0].name);
  l.items[0].name = NULL;
}
