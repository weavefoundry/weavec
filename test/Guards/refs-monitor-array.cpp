// RFC 0058 §8, amendment 14: the monitor's holder may be an array of
// pointers (a std::vector<Session *>'s buffer), whose layout is one pointer
// that is not a link at every element. The store here is one the compiler
// cannot see (an asm statement in a guarded function).
// UNSUPPORTED: libcxx-before-20
// RUN: %weavec_cxx -std=c++20 -O2 -g -fweavec-safe -fweavec-checks=verify %s -o %t
// RUN: env WEAVEC_RT_QUARANTINE=1 %t 2>&1 | FileCheck %s
#include <weavec.h>
#include <cstdio>
#include <memory>
#include <vector>

struct Session {
  int user;
  long balance;
};

WEAVEC_GUARDED __attribute__((noinline)) void keep(Session **slot,
                                                   Session *s) {
#if defined(__aarch64__)
  asm volatile("str %1, [%0]" : : "r"(slot), "r"(s) : "memory");
#else
  asm volatile("movq %1, (%0)" : : "r"(slot), "r"(s) : "memory");
#endif
}

class Table {
public:
  Table() : rows_(4) {}
  Session **slot(std::size_t i) { return &rows_.at(i); }

private:
  std::vector<Session *> rows_;
};

int main() {
  auto table = std::make_unique<Table>();
  auto s = std::make_unique<Session>();
  keep(table->slot(2), s.get());
  // CHECK: weavec: weavec.proven: unmarked-reference at {{.*}}refs-monitor-array.cpp:[[@LINE+1]]:{{[0-9]+}}: the 16-byte heap block of type 'Session' at 0x{{[0-9a-f]+}} has no mark and offset 16 of a 'Session *' at 0x{{[0-9a-f]+}} points to it
  s.reset();
  for (int i = 0; i < 1000; ++i)
    auto t = std::make_unique<Session>();
  // CHECK: done
  std::printf("done\n");
}
