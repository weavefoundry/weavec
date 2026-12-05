// RFC 0056 §3: a local array passed to a helper that writes at the index it is
// given, one past the array: the bound is the local's record.
// FLAGS: -O2 -fweavec-safe
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

__attribute__((noinline)) void put(char *buffer, size_t at, char c) {
  buffer[at] = c; // TRAP: pointer-out-of-bounds
}

__attribute__((noinline)) int fill(size_t n) {
  char digits[8];
  for (size_t i = 0; i < 8; i++)
    digits[i] = (char)('0' + i);
  put(digits, n, '!');
  return digits[0] + digits[7];
}

WEAVEC_GUARDED int main(int argc, char **argv) {
  (void)argv;
  printf("%d\n", fill((size_t)argc + 7));
  return 0;
}
