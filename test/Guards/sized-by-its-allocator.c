// UNSUPPORTED: host-darwin
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O2 -g -fweavec-safe -c %t/lib.c -o %t/lib.o
// RUN: %weavec_cc -O2 -g %t/user.c %t/lib.o -o %t/user
// RUN: %t/user | FileCheck %s
// RUN: not --crash %t/user past 2>&1 | FileCheck --check-prefix=PAST %s
// RUN: not --crash %t/user counted 2>&1 | FileCheck --check-prefix=PAST %s
// RUN: not --crash %t/user short 2>&1 | FileCheck --check-prefix=SHORT %s
// RUN: %weavec_cc -O0 -g -fweavec-safe -c %t/lib.c -o %t/full.o
// RUN: %weavec_cc -O0 -g %t/user.c %t/full.o -o %t/full
// RUN: %t/full | FileCheck %s
// RUN: not --crash %t/full past 2>&1 | FileCheck --check-prefix=PAST %s

// RFC 0054 amendment 51: memory that an allocator of the program's gives, from
// a mapping, has no record. It has the size that the allocator's declaration
// says, and a conversion of it to a struct has that too.

// CHECK: 15 15 3
// PAST: weavec: pointer-out-of-bounds at {{.*}}lib.c:
// A block of the heap is as large as it is, whatever the declaration says.
// SHORT: weavec: {{(pointer-out-of-bounds|bounds-conversion|heap-buffer-overflow|intra-object-overflow)}} at {{.*}}lib.c:

//--- lib.h
#include <stddef.h>
#include <weavec.h>
struct suite {
  void *WEAVEC_OWNED WEAVEC_SIZED_BY(size) (*alloc)(size_t size);
  void (*release)(void *WEAVEC_OWNED p);
};
size_t use(const struct suite *s, size_t last);
size_t use_items(const struct suite *s, int last);
void *WEAVEC_OWNED WEAVEC_SIZED_BY(bytes) get(int zone, int bytes);

//--- lib.c
#include "lib.h"
#include <string.h>
struct item {
  const char *name;
  size_t n, m, k;
};
size_t use(const struct suite *s, size_t last) {
  struct item *items = s->alloc(16 * sizeof *items);
  if (items == NULL)
    return 0;
  memset(items, 0, 16 * sizeof *items);
  for (size_t i = 0; i < 16; ++i)
    items[i].n = i;
  size_t r = items[last].n;
  s->release(items);
  return r;
}
size_t use_items(const struct suite *s, int last) {
  struct item *items = get(1, 16 * (int)sizeof *items);
  if (items == NULL)
    return 0;
  for (int i = 0; i < 16; ++i)
    items[i].n = (size_t)i;
  size_t r = items[last].n;
  s->release(items);
  return r;
}

//--- user.c
#include "lib.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
static void *from(size_t n) {
  return mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1,
              0);
}
void *get(int zone, int bytes) { return zone ? from((size_t)bytes) : NULL; }
static void *little(size_t n) { return malloc(n / 2); }
static void none(void *p) { (void)p; }
int main(int argc, char **argv) {
  const char *how = argc > 1 ? argv[1] : "";
  struct suite s = {from, none};
  if (strcmp(how, "short") == 0)
    s.alloc = little;
  printf("%zu %zu 3\n", use(&s, strcmp(how, "past") == 0 ? 16 : 15),
         use_items(&s, strcmp(how, "counted") == 0 ? 16 : 15));
  return 0;
}
