// Two notes that say the way out as this program can write it: a member whose
// blocks go to `munmap` is not released with `free`, and a member that is
// `WEAVEC_BORROWED` is not one to add `WEAVEC_ESCAPES` to.
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe %s 2>&1 | FileCheck %s

#include <stddef.h>
#include <sys/mman.h>
#include <weavec.h>

struct mapping {
  void *WEAVEC_OWNED WEAVEC_SIZED_BY(size) map;
  size_t size;
};

int mapping_open(struct mapping *m, int fd, size_t size) {
  void *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
  if (map == MAP_FAILED)
    return -1;
  m->map = map;
  m->size = size;
  return 0;
}

// CHECK: error: 'm.map' is initialized again by 'mapping_open' while it may still own its block [weavec-safe:owner-leak]
// CHECK: note: 'm.map' owns a block since here; release it first ('munmap(m.map, ...);')
void twice(int fd) {
  struct mapping m = {0};
  mapping_open(&m, fd, 4096);
  mapping_open(&m, fd, 4096);
  munmap(m.map, m.size);
}

struct regex {
  int size;
};
struct worker {
  const struct regex *WEAVEC_BORROWED regex;
};
static const struct regex *kept;
static void keep(const struct regex *WEAVEC_ESCAPES re) { kept = re; }

// CHECK: error: 'regex' was loaded from a WEAVEC_BORROWED field, so it is borrowed, and cannot be passed to the escaping parameter 're' [weavec-safe:escape]
// CHECK: note: remove WEAVEC_BORROWED from the member 'regex' (a parameter that is stored in it is then WEAVEC_ESCAPES), or pass a copy of what it points to
// CHECK-NOT: fix (certain)
void work(const struct worker *WEAVEC_ESCAPES w) { keep(w->regex); }
