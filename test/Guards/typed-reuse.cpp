// RFC 0045 §3: in a fast safe C++ program the block a std::unique_ptr
// releases is the next block of its type, unless (RFC 0058 §7) a pointer
// to it was stored in memory: here a raw pointer member, whose store marks
// it. RFC 0048 §2.1: the member is believed when it is loaded, so its use
// after the release reads the released block, zeroed, before and after
// the next allocation of the type, which is another block. Guarded code
// that reads it stops, in the fast build as in the checked one: until a
// sweep the marked block's shadow says released. The checked build
// reports the safe function's use with its guard.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s --check-prefix=REUSE
// RUN: %t stale | FileCheck %s --check-prefix=STALE
// RUN: not --crash %t guarded 2>&1 | FileCheck %s --check-prefix=PEEK
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: not --crash %t.full stale 2>&1 | FileCheck %s
// RUN: not --crash %t.full guarded 2>&1 | FileCheck %s --check-prefix=PEEK
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-checks=verify %s -o %t.verify
// RUN: not --crash %t.verify guarded 2>&1 | FileCheck %s --check-prefix=PEEK
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>
#include <weavec.h>

struct Item {
  int v = 0;
  long w = 0;
};

struct Cache {
  std::vector<std::unique_ptr<Item>> items;
  const Item *last = nullptr;
  [[gnu::noinline]] void remember() { last = items.back().get(); }
  [[gnu::noinline]] int recall() const { return last->v; }
};

[[gnu::noinline]] void drop(Cache &cache) { cache.items.pop_back(); }
WEAVEC_GUARDED bool asked(int argc, char **argv, const char *mode) {
  return argc > 1 && std::strcmp(argv[1], mode) == 0;
}
WEAVEC_GUARDED [[gnu::noinline]] int peek(const Cache &cache) {
  return cache.last->v;
}

int main(int argc, char **argv) {
  Cache cache;
  cache.items.push_back(std::make_unique<Item>());
  cache.items.back()->v = 7;
  cache.remember();
  drop(cache);
  if (asked(argc, argv, "guarded")) {
    // PEEK: weavec: heap-use-after-free at {{.*}}typed-reuse.cpp:{{[0-9]+}}:{{[0-9]+}}: read of 4 bytes
    std::printf("guarded %d\n", peek(cache));
    return 0;
  }
  if (asked(argc, argv, "stale")) {
    // STALE: stale 0
    // CHECK: weavec: heap-use-after-free at {{.*}}typed-reuse.cpp:{{[0-9]+}}:{{[0-9]+}}: read of 4 bytes
    std::printf("stale %d\n", cache.recall());
    return 0;
  }
  cache.items.push_back(std::make_unique<Item>());
  cache.items.back()->v = 9;
  // REUSE: 0
  std::printf("%d\n", cache.recall());
  return 0;
}
