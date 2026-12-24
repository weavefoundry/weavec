// RFC 0058 §8: under -fweavec-checks=verify the runtime watches each typed
// block safe code releases with no mark; a sweep that finds a pointer to
// one, in a live heap block at a place its type does not call a link,
// reports it as proven wrong (a store compiled without its mark), at the
// release, and the program goes on. The store here is one the compiler
// cannot see (an asm statement in a guarded function).
// RUN: %weavec_cxx -std=c++20 -O2 -g -fweavec-safe -fweavec-checks=verify %s -o %t
// RUN: env WEAVEC_RT_QUARANTINE=1 %t 2>&1 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t.fast
// RUN: env WEAVEC_RT_QUARANTINE=1 %t.fast 2>&1 | FileCheck %s --check-prefix=FAST
#include <weavec.h>
#include <cstdio>
#include <memory>

struct Session {
  int user;
  long balance;
};
struct Request {
  Session *session;
  long amount;
};

WEAVEC_GUARDED __attribute__((noinline)) void keep(Request *r, Session *s) {
#if defined(__aarch64__)
  asm volatile("str %1, [%0]" : : "r"(&r->session), "r"(s) : "memory");
#else
  asm volatile("movq %1, (%0)" : : "r"(&r->session), "r"(s) : "memory");
#endif
}

int main() {
  auto r = std::make_unique<Request>();
  auto s = std::make_unique<Session>();
  keep(r.get(), s.get());
  // CHECK: weavec: weavec.proven: unmarked-reference at {{.*}}refs-monitor.cpp:[[@LINE+1]]:{{[0-9]+}}: the 16-byte heap block of type 'Session' at 0x{{[0-9a-f]+}} has no mark and offset 0 of a 'Request' at 0x{{[0-9a-f]+}} points to it
  s.reset();
  for (int i = 0; i < 1000; ++i)
    auto t = std::make_unique<Request>();
  // CHECK: done
  // FAST-NOT: unmarked-reference
  // FAST: done
  std::printf("done\n");
}
