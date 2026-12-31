// RFC 0053, amendment 249: a borrow into what a `thread_local` owns, given to a
// function of another file that empties the `thread_local`: the blocks of its
// type wait while the call runs, so the borrow reads its own block, zeroed, and
// never the object that was made since.
//
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %t/main.cpp %t/use.cpp -o %t/run
// RUN: %t/run | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full \
// RUN:   %t/main.cpp %t/use.cpp -o %t/full
// RUN: not --crash %t/full 2>&1 | FileCheck %s --check-prefix=FULL
//
// CHECK: accessor 1000
// CHECK: direct 2000
// CHECK: member 3000
// FULL: weavec: heap-use-after-free at {{.*}}use.cpp:

//--- item.h
#include <memory>
#include <vector>
#include <weavec.h>

struct Item {
  long id = 0;
  long more[3] = {};
};
using Items = std::vector<std::unique_ptr<Item>>;

struct Registry {
  Items items;
  long visit() const;
  static Registry &get();
};

void refill();
long use(const Item &item);

//--- main.cpp
#include "item.h"

#include <cstdio>

static thread_local Items mine;

Registry &Registry::get() {
  thread_local Registry registry;
  return registry;
}

static void set(Items &items, long id) {
  items.clear();
  items.push_back(std::make_unique<Item>());
  items[0]->id = id;
}

void refill() {
  for (Items *each : {&mine, &Registry::get().items}) {
    each->clear();
    for (int i = 0; i < 4; ++i) {
      each->push_back(std::make_unique<Item>());
      each->back()->id = 666;
    }
  }
}

int main() {
  set(Registry::get().items, 1);
  std::printf("accessor %ld\n", use(*Registry::get().items[0]));
  set(mine, 2);
  std::printf("direct %ld\n", use(*mine[0]));
  set(Registry::get().items, 3);
  std::printf("member %ld\n", Registry::get().visit());
}

//--- use.cpp
#include "item.h"

long use(const Item &item) {
  const long before = item.id;
  refill();
  return before * 1000 + item.id;
}

long Registry::visit() const {
  const Item &item = *items[0];
  const long before = item.id;
  refill();
  return before * 1000 + item.id;
}
