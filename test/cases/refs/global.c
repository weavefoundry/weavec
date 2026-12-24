// RFC 0058: a reference kept in a global. Its block waits for a sweep;
// the fast build also keeps the guard of an access through a pointer a safe
// function loads from a global, which stops the stale use.
// FLAGS: -O2 -fweavec-safe
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct config { long level; long limit; };

static struct config *current;

__attribute__((noinline)) long limit(void) {
  return current->limit; // TRAP: heap-use-after-free
}

int main(void) {
  struct config *first = calloc(1, sizeof *first);
  if (first == NULL)
    return 1;
  first->limit = 5;
  current = first;
  free(first);
  struct config *second = calloc(1, sizeof *second);
  if (second == NULL)
    return 1;
  second->limit = 99;
  const long seen = limit();
  printf("%ld\n", seen);
  if (seen != 0)
    abort();
  free(second);
  return 0;
}
