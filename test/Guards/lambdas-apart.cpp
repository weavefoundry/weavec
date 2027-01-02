// RFC 0047 amendment 25: Clang gives a function's lambdas no number, and their
// symbols then have the order in which the code generator first met them: `add`
// is called first here. What the rules find of one lambda is not taken for
// another's.
// RUN: %weavec_cxx -std=c++20 -O2 -g -w -fweavec-safe %s -o %t
// RUN: %t 0 | FileCheck %s
// RUN: not --crash %t 9 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: %weavec_cxx -std=c++20 -O0 -g -w -fweavec-safe -fweavec-safe-checks=bounds %s -o %t.bounds
// RUN: %t.bounds 0 | FileCheck %s
// RUN: not --crash %t.bounds 9 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: %weavec_cxx -std=c++20 -O0 -g -w -fweavec-safe %s -o %t.full
// RUN: %t.full 0 | FileCheck %s
#include <cstdio>
#include <cstdlib>
#include <weavec.h>

[[gnu::noinline]] int run(int k, int more) {
  const int one = k;
  const int many[4] = {1, 2, 3, k};
  auto sum = [](const int *WEAVEC_COUNTED_BY(n) p, int n) {
    int s = 0;
    for (int i = 0; i < n; ++i)
      s += p[i];
    return s;
  };
  auto add = [](const int *p, int n) { return *p + n; };
  int r = add(&one, 100);
  r += sum(many, 4 + more); // PAST: weavec: pointer-out-of-bounds at {{.*}}lambdas-apart.cpp:[[@LINE]]
  return r;
}

auto global = [](int n) { return n * 2; };

int main(int argc, char **argv) {
  // CHECK: 116 6
  std::printf("%d %d\n", run(5, argc > 1 ? std::atoi(argv[1]) : 0), global(3));
}
