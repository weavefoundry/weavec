// RFC 0056 amendment 51: a table that the optimizer makes keeps the alignment
// it was given, once a byte follows it.
//
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe -S -emit-llvm %s -o - \
// RUN:   | FileCheck %s --check-prefix=IR
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// IR-NOT: = private unnamed_addr constant <{ [256 x i32], i8 }> {{.*}}, align {{[1248]$}}
static uint32_t crc(const void *data, size_t n) {
  static uint32_t table[256];
  if (!table[1])
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++)
        c = c & 1 ? 0xedb88320u ^ c >> 1 : c >> 1;
      table[i] = c;
    }
  const uint8_t *p = data;
  uint32_t c = ~0u;
  while (n--)
    c = table[(c ^ *p++) & 0xff] ^ c >> 8;
  return ~c;
}

int main(void) {
  const char *text = "123456789";
  // CHECK: cbf43926
  printf("%x\n", (unsigned)crc(text, strlen(text)));
  return 0;
}
