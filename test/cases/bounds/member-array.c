// RFC 0056 §3: a pointer to an array member of a struct, indexed past the member
// into the next one: the bound is the member, not the block.
// FLAGS: -O2 -fweavec-safe
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct packet { int header[4]; int secret; };

__attribute__((noinline)) int word(const int *words, size_t i) {
  return words[i]; // TRAP: pointer-out-of-bounds
}

WEAVEC_GUARDED int main(void) {
  struct packet *packet = calloc(1, sizeof *packet);
  if (packet == NULL)
    return 1;
  packet->secret = 42;
  printf("%d\n", word(packet->header, 4));
  free(packet);
  return 0;
}
