// RFC 0056 §3: a scan for a separator that a string does not hold steps past its
// terminator and the end of its block.
// FLAGS: -O2 -fweavec-safe
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

__attribute__((noinline)) size_t field(const char *text) {
  size_t n = 0;
  while (text[n] != ',') // TRAP: pointer-out-of-bounds
    n++;
  return n;
}

WEAVEC_GUARDED int main(void) {
  char *text = malloc(6);
  if (text == NULL)
    return 1;
  memcpy(text, "weave", 6);
  printf("%zu\n", field(text));
  free(text);
  return 0;
}
