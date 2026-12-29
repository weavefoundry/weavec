// RFC 0058: a reference kept in a global. Its block waits for a sweep;
// the fast build also keeps the guard of an access through a pointer a safe
// function loads from a global, which stops the stale use.
// FLAGS: -O2 -fweavec-safe
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct config { long level; long limit; };

static struct config *current;

// (Where one function keeps the reference and releases the block, that is
// `escape`: RFC 0043 amendment 223.)
__attribute__((noinline)) static void use(struct config *WEAVEC_ESCAPES c) {
  current = c;
}

__attribute__((noinline)) long limit(void) {
  return current->limit; // TRAP: heap-use-after-free
}

int main(void) {
  struct config *first = calloc(1, sizeof *first);
  if (first == NULL)
    return 1;
  first->limit = 5;
  use(first);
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
