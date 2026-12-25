// RFC 0056 amendment 43: what the program maps is a record: a file read
// through a pointer with no declared bound reaches to the end of its mapping.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.plain
// RUN: %t.fast | FileCheck %s
// RUN: %t.full | FileCheck %s
// RUN: %t.plain | FileCheck %s
// RUN: not --crash %t.fast past 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: not --crash %t.full past 2>&1 | FileCheck %s --check-prefix=PAST
#include <stdio.h>
#include <sys/mman.h>
#include <weavec.h>

struct image {
  const unsigned char *bytes;
  size_t size;
};

__attribute__((noinline)) static unsigned long sum(const struct image *image, size_t n) {
  unsigned long total = 0;
  for (size_t i = 0; i < n; i++)
    // PAST: weavec: pointer-out-of-bounds at {{.*}}found-bounds-mapping.c:[[@LINE+2]]:14: read of 1 bytes at
    // PAST: weavec: the bounds were found: 0x{{[0-9a-f]+}} is 0 bytes inside the 5000-byte mapping at 0x{{[0-9a-f]+}}{{$}}
    total += image->bytes[i];
  return total;
}

WEAVEC_GUARDED static void unmap(unsigned char *made) { munmap(made, 5000); }

int main(int argc, char **argv) {
  (void)argv;
  unsigned char *made = mmap(NULL, 5000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (made == MAP_FAILED)
    return 1;
  made[4096] = 7;
  made[4999] = 1;
  const struct image image = {made, 5000};
  // CHECK: 8
  printf("%lu\n", sum(&image, image.size + (argc > 1 ? 1 : 0)));
  unmap(made);
  return 0;
}
