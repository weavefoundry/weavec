// RFC 0058 amendment 20 (issue 104): a pointer kept in a member of an object
// marks its block though the optimizer makes the object a value of one
// function (a local whose member functions are inlined): the store is gone
// by the time the marks are made, but not the loads after the block's
// release. However the pointer came to be there, the stale member reads its
// own dead object, zeroed, and never a later one. (What a `std::pair` holds is
// read against the shadow, RFC 0056 amendment 74, which tells that the object
// is dead.)
// PAIR: weavec: heap-use-after-free at {{.*}}refs-inlined.cpp:
// RUN: %weavec_cxx -std=c++20 -O1 -fweavec-safe %s -o %t.1
// RUN: %t.1 | FileCheck %s
// RUN: not --crash %t.1 pair 2>&1 | FileCheck %s --check-prefix=PAIR
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t.2
// RUN: %t.2 | FileCheck %s
// RUN: not --crash %t.2 pair 2>&1 | FileCheck %s --check-prefix=PAIR
// RUN: %weavec_cxx -std=c++20 -O3 -fweavec-safe %s -o %t.3
// RUN: %t.3 | FileCheck %s
// RUN: not --crash %t.3 pair 2>&1 | FileCheck %s --check-prefix=PAIR
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: not --crash %t.full 2>&1 | FileCheck %s --check-prefix=FULL
// FULL: weavec: heap-use-after-free at
#include <weavec.h>
#include <cstdio>
#include <memory>
#include <tuple>
#include <utility>

struct User {
  int id = 0;
};
struct Seen {
  const User *last = nullptr;
};

struct Cache {
  std::unique_ptr<User> current;
  const User *last = nullptr;
  Seen nested;
  void signIn(int id) {
    current.reset();
    current = std::make_unique<User>();
    current->id = id;
  }
  void set() { last = current.get(); }
  void setNested() { nested.last = current.get(); }
  void swap() { (void)std::exchange(last, current.get()); }
  void whole() { nested = Seen{current.get()}; }
};

static int byMember() {
  Cache cache;
  cache.signIn(7);
  cache.set();
  int sum = 0;
  for (int id = 1; id < 40; ++id) {
    cache.signIn(id);
    sum += cache.last->id;
  }
  return sum;
}
static int byNested() {
  Cache cache;
  cache.signIn(7);
  cache.setNested();
  int sum = 0;
  for (int id = 1; id < 40; ++id) {
    cache.signIn(id);
    sum += cache.nested.last->id;
  }
  return sum;
}
static int byExchange() {
  Cache cache;
  cache.signIn(7);
  cache.swap();
  int sum = 0;
  for (int id = 1; id < 40; ++id) {
    cache.signIn(id);
    sum += cache.last->id;
  }
  return sum;
}
static int byWhole() {
  Cache cache;
  cache.signIn(7);
  cache.whole();
  int sum = 0;
  for (int id = 1; id < 40; ++id) {
    cache.signIn(id);
    sum += cache.nested.last->id;
  }
  return sum;
}

// The library stores into its own class, a member of the program's.
struct Paired {
  std::unique_ptr<User> current;
  std::pair<const User *, int> last{};
  void signIn(int id) {
    current.reset();
    current = std::make_unique<User>();
    current->id = id;
  }
  void set() { last = std::make_pair(current.get(), 1); }
  int seen() const { return last.first->id; }
};
struct Tied {
  std::unique_ptr<User> current;
  const User *last = nullptr;
  int count = 0;
  void signIn(int id) {
    current.reset();
    current = std::make_unique<User>();
    current->id = id;
  }
  void set() { std::tie(last, count) = std::make_tuple(current.get(), 1); }
};
static int byPair() {
  Paired cache;
  cache.signIn(7);
  cache.set();
  int sum = 0;
  for (int id = 1; id < 40; ++id) {
    cache.signIn(id);
    sum += cache.seen();
  }
  return sum;
}
static int byTie() {
  Tied cache;
  cache.signIn(7);
  cache.set();
  int sum = 0;
  for (int id = 1; id < 40; ++id) {
    cache.signIn(id);
    sum += cache.last->id;
  }
  return sum;
}

int main(int argc, char **) {
  if (argc > 1) {
    std::printf("pair %d\n", byPair());
    return 0;
  }
  // CHECK: member 0
  std::printf("member %d\n", byMember());
  // CHECK: nested 0
  std::printf("nested %d\n", byNested());
  // CHECK: exchange 0
  std::printf("exchange %d\n", byExchange());
  // CHECK: whole 0
  std::printf("whole %d\n", byWhole());
  // CHECK: tie 0
  std::printf("tie %d\n", byTie());
}
