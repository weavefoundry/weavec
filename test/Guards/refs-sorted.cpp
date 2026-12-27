// RFC 0047 amendment 25: `std::sort` and `std::stable_sort` with a lambda are
// the library's code, whose iterators the rules follow: they mark no element's
// block and none of the vector's, and each goes back to its pool.
// (An older libc++ keeps the buffer it sorts in in a `std::unique_ptr` that is
// no link: RFC 0058 amendment 18.)
// UNSUPPORTED: libcxx-before-20
// RUN: %weavec_cxx -std=c++20 -O2 -w -fweavec-safe %s -o %t
// RUN: env WEAVEC_RT_STATS=1 %t 2>&1 | FileCheck %s
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

struct Entry {
  std::string name;
  int size;
};

[[gnu::noinline]] static int first(int n, bool named) {
  std::vector<Entry> all;
  for (int i = 0; i < n; ++i)
    all.push_back({std::to_string(1000000000000000000 - i) + " long", i % 7});
  if (named)
    std::stable_sort(
        all.begin(), all.end(),
        [](const Entry &a, const Entry &b) { return a.name < b.name; });
  else
    std::sort(all.begin(), all.end(), [](const Entry &a, const Entry &b) {
      return a.size < b.size;
    });
  return all.front().size;
}

int main() {
  int sum = 0;
  for (int i = 0; i < 50; ++i)
    sum += first(100, true) + first(100, false);
  // CHECK: 50
  // CHECK-NOT: referenced releases of 'Entry'
  // CHECK-NOT: referenced releases of 'char'
  std::printf("%d\n", sum);
}
