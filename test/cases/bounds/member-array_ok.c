// RFC 0056 §3: the twin of member-array.c: the index is inside the member.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct packet { int header[4]; int secret; };

__attribute__((noinline)) int word(const int *words, size_t i) {
  return words[i];
}

WEAVEC_GUARDED int main(void) {
  struct packet *packet = calloc(1, sizeof *packet);
  if (packet == NULL)
    return 1;
  packet->secret = 42;
  printf("%d\n", word(packet->header, 3));
  free(packet);
  return 0;
}
