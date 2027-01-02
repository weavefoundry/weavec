// RFC 0036 amendment 12: pages that the program unmapped are not mapped again
// while a pointer into them is kept, so that a stale one finds no other
// mapping. A length that is no whole page stands for its pages.
// RUN: %weavec_cc -O2 -fweavec-safe -std=gnu17 %s -o %t
// RUN: not --crash %t 2>&1 | FileCheck %s
// RUN: %t again | FileCheck --check-prefix=AGAIN %s
// RUN: %weavec_cc -O1 %s -o %t.guarded
// RUN: not --crash %t.guarded 2>&1 | FileCheck %s
// RUN: %t.guarded again | FileCheck --check-prefix=AGAIN %s
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <weavec.h>

struct bytes {
  const char *WEAVEC_COUNTED_BY(size) data;
  size_t size;
};
struct object {
  struct bytes image;
};

__attribute__((noinline)) static void add(struct object *o, struct bytes b) {
  o->image = b;
}

static char *WEAVEC_OWNED WEAVEC_COUNTED_BY(size) map(size_t size) {
  char *p = mmap(NULL, size, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  return p == MAP_FAILED ? NULL : p;
}

// Many of them, which nothing points to when they are unmapped: their pages
// are given back.
static int again(void) {
  for (int i = 0; i < 20000; i++) {
    char *p = map(1 << 20);
    if (!p)
      return 1;
    p[i] = 1;
    munmap(p, 1 << 20);
  }
  puts("done"); // AGAIN: done
  return 0;
}

int main(int argc, char **argv) {
  if (argc > 1 && strcmp(argv[1], "again") == 0)
    return again();
  struct object o;
  char *first = map(100);
  if (!first)
    return 1;
  strcpy(first, "first");
  add(&o, (struct bytes){first, 100});
  munmap(first, 100);
  char *second = map(100);
  if (!second)
    return 1;
  strcpy(second, "SECRET");
  // CHECK: weavec: memory-fault
  // CHECK: is the {{[0-9]+}}-byte mapping at 0x{{[0-9a-f]+}}{{.*}} unmapped
  // CHECK-NOT: allocated
  // CHECK-NOT: SECRET
  printf("%c\n", o.image.data[0]);
  munmap(second, 100);
}
