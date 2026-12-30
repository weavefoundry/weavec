// RFC 0056 amendment 78: an answer about a local that is one number ends with
// the local, whose space is an array's afterwards.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct sum {
  uint8_t *WEAVEC_OWNED data;
  size_t bytes;
};

__attribute__((always_inline)) static inline void
put(struct sum *s, const void *from, size_t count) {
  memcpy(s->data + s->bytes, from, count);
  s->bytes += count;
}

#define WORD(a, b)                                                             \
  do {                                                                         \
    uint8_t word[2] = {(uint8_t)(a), (uint8_t)(b)};                            \
    put(s, word, two);                                                         \
  } while (0)

__attribute__((noinline)) static void encode(struct sum *s, unsigned value,
                                             size_t one, size_t two) {
  // The words share their space with 'length', as in every large frame.
  for (int turn = 0; turn < 3; turn++) {
    {
      uint8_t length = (uint8_t)(value + (unsigned)turn);
      put(s, &length, one);
    }
    WORD(value >> 8U, value);
    WORD(turn, 3);
    WORD(value, turn);
    WORD(2, value);
    WORD(turn, value);
    WORD(value, value);
    WORD(turn, turn);
    WORD(1, turn);
    WORD(turn, 1);
    WORD(value >> 4U, turn);
    WORD(turn, value >> 4U);
  }
}

int main(int argc, char **argv) {
  struct sum s = {calloc(256, 1), 0};
  if (s.data == NULL)
    return 1;
  (void)argv;
  encode(&s, (unsigned)argc, (size_t)argc, (size_t)argc + 1);
  // CHECK: 69 bytes
  printf("%zu bytes, %d\n", s.bytes, s.data[1]);
  free(s.data);
  return 0;
}
