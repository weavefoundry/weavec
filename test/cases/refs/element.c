// RFC 0058: references kept in an array of pointers on the heap (elements,
// not members), stored by guarded code, which marks as safe code does
// (RFC 0058 §6). Each released block waits for a sweep; an access through
// a pointer loaded from an array of pointers outside a struct keeps its
// guard in the fast build too, which stops the stale use.
// FLAGS: -O2 -fweavec-safe
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct item { long id; long value; };

__attribute__((noinline)) long sum(struct item *const *items, size_t n) {
  long total = 0;
  for (size_t i = 0; i < n; ++i)
    total += items[i]->value; // TRAP: heap-use-after-free
  return total;
}

WEAVEC_GUARDED int main(void) {
  enum { N = 8 };
  struct item **index = calloc(N, sizeof *index);
  struct item *made[N];
  if (index == NULL)
    return 1;
  for (size_t i = 0; i < N; ++i) {
    made[i] = calloc(1, sizeof *made[i]);
    if (made[i] == NULL)
      return 1;
    made[i]->value = 1;
    index[i] = made[i];
  }
  for (size_t i = 0; i < N; ++i)
    free(made[i]);
  for (size_t i = 0; i < N; ++i) {
    made[i] = calloc(1, sizeof *made[i]);
    if (made[i] == NULL)
      return 1;
    made[i]->value = 1000;
  }
  const long seen = sum(index, N);
  printf("%ld\n", seen);
  if (seen != 0)
    abort();
  for (size_t i = 0; i < N; ++i)
    free(made[i]);
  free(index);
  return 0;
}
