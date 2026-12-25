// RFC 0056 §2: a pointer into an array whose bound is found, returned from
// inside a loop, is compared with that bound on the path that returns it; the
// path that ends the loop returns null.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.0 && %t.0 | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.2 && %t.2 | FileCheck %s
// RUN: not --crash %t.2 past 2>&1 | FileCheck %s --check-prefix=PAST
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct entry {
  int key;
  int value;
};
struct map {
  struct entry *WEAVEC_OWNED entries;
  size_t count;
};

__attribute__((noinline)) static struct entry *find(struct map *m, int key) {
  for (size_t i = 0; i < m->count; i++)
    if (m->entries[i].key == key)
      return &m->entries[i];
  return NULL;
}
__attribute__((noinline)) static struct entry *at(struct map *m, size_t i,
                                                  size_t limit) {
  for (size_t j = 0; j < limit; j++)
    if (i == j)
      return &m->entries[j];
  return NULL;
}

int main(int argc, char **argv) {
  (void)argv;
  struct map m = {.entries = calloc(3, sizeof(struct entry)), .count = 3};
  if (!m.entries)
    return 1;
  for (int i = 0; i < 3; i++)
    m.entries[i] = (struct entry){.key = i, .value = 10 * i};
  struct entry *found = find(&m, 2);
  // CHECK: {{^}}20 none{{$}}
  printf("%d %s\n", found ? found->value : -1, find(&m, 7) ? "some" : "none");
  if (argc > 1) {
    // PAST: weavec: bounds-conversion at {{.*}}found-bounds-returned.c
    struct entry *past = at(&m, 5, 9);
    printf("%d\n", past ? past->value : -1);
  }
  free(m.entries);
  return 0;
}
