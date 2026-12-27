// RFC 0039 amendment 22: a function that always throws leaves the frames above
// the handler as they were: what a guarded caller's local is, and where it ends,
// is still known after the exception.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -DLIBRARY -c %s -o %t.lib.o
// RUN: %weavec_cxx -std=c++20 -O1 -c %s -o %t.main.o
// RUN: %weavec_cxx %t.lib.o %t.main.o -o %t
// RUN: %t | FileCheck %s
// RUN: not --crash %t x 2>&1 | FileCheck %s --check-prefix=PAST
// CHECK: 40 40
// PAST: weavec: {{pointer-out-of-bounds|stack-buffer-overflow}} at {{.*}}stack-after-throw.cpp
#include <cstdio>
#include <stdexcept>

long sum(const int *p, int n);
void fail();
#ifdef LIBRARY
long sum(const int *p, int n) {
  long all = 0;
  for (int i = 0; i < n; ++i)
    all += p[i];
  return all;
}
[[gnu::noinline]] static void stop(const char *why) {
  throw std::runtime_error(why);
}
void fail() {
  try {
    stop("no");
  } catch (const std::exception &) {
  }
}
#else
int main(int argc, char **) {
  int values[8] = {5, 5, 5, 5, 5, 5, 5, 5};
  const long before = sum(values, 8);
  fail();
  std::printf("%ld %ld\n", before, sum(values, argc > 1 ? 9 : 8));
}
#endif
