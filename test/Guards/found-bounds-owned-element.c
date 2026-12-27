// A pointer read from an owner in an array element, and given to a function
// where it is read, has the bound of its block: it was taken for a pointer to
// one object, and `memcmp(slots[i].key, …)` stopped a correct program (RFC
// 0056 amendment 63).
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s --check-prefix=OK
// OK: 1 1 12
// RUN: not --crash %t key 2>&1 | FileCheck %s --check-prefix=KEY
// KEY: weavec: pointer-out-of-bounds at {{.*}}found-bounds-owned-element.c:[[@LINE+13]]:
// RUN: not --crash %t values here 2>&1 | FileCheck %s --check-prefix=VALUES
// VALUES: weavec: pointer-out-of-bounds at {{.*}}found-bounds-owned-element.c:[[@LINE+19]]:
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct slot {
  char *WEAVEC_OWNED key;
  int *WEAVEC_OWNED values;
};
static int same(struct slot *slots, size_t i, const char *key, size_t length) {
  return memcmp(slots[i].key, key, length) == 0;
}
static int first(struct slot *slots, const char *key, size_t length) {
  return memcmp(slots[1].key, key, length) == 0;
}
static int sum(const int *values, int count) {
  int total = 0;
  for (int i = 0; i < count; i++)
    total += values[i];
  return total;
}
static int total(struct slot *slots, size_t i, int count) {
  return sum(slots[i].values, count);
}

int main(int argc, char **argv) {
  (void)argv;
  struct slot *slots = calloc(2, sizeof *slots);
  if (slots == NULL)
    abort();
  slots[1].key = strdup("abcd");
  slots[1].values = calloc(4, sizeof(int));
  if (slots[1].key == NULL || slots[1].values == NULL)
    abort();
  for (int i = 0; i < 4; i++)
    slots[1].values[i] = 3;
  size_t length = argc == 2 ? 8 : 3;
  int count = argc == 3 ? 5 : 4;
  printf("%d ", same(slots, 1, "abcdefgh", length));
  printf("%d ", first(slots, "abcdefgh", length));
  printf("%d\n", total(slots, 1, count));
  free(slots[1].key);
  slots[1].key = NULL;
  free(slots[1].values);
  slots[1].values = NULL;
  free(slots);
  return 0;
}
