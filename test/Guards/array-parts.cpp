// RFC 0046, amendment 57: <weavec/parts.h> cuts arrays the same way in every
// kind of build, its threads change what they were given, and a part that would
// be outside stops the program.
// RUN: %weavec_cxx %cxx_threads -std=c++20 -g -O2 -fweavec-safe %s -o %t.o2 && %t.o2 fine | FileCheck %s
// RUN: %weavec_cxx %cxx_threads -std=c++20 -g -O0 %s -o %t.o0 && %t.o0 fine | FileCheck %s
// RUN: %weavec_cxx %cxx_threads -std=c++20 -g -O2 -fweavec-safe -fweavec-checks=verify %s -o %t.v && %t.v fine | FileCheck %s
// RUN: not --crash %t.o2 split 2>&1 | FileCheck %s --check-prefix=OUTSIDE
// RUN: not --crash %t.o2 past 2>&1 | FileCheck %s --check-prefix=OUTSIDE
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <numeric>
#include <span>
#include <string_view>
#include <thread>
#include <vector>
#include <weavec/parts.h>

// OUTSIDE: {{Assertion '.*' failed|weavec: (library-assertion|heap-buffer-overflow) at}}

static void add(std::span<int> part, int n) {
  for (int &each : part)
    each += n;
}

static void sizes(const std::vector<int> &v, std::size_t size) {
  std::printf("%zu:", weavec::chunks(v, size).size());
  for (const auto part : weavec::chunks(v, size))
    std::printf(" %zu", part.size());
  std::printf(" |");
  for (std::size_t i = 0; i < 5; ++i)
    std::printf(" %zu", weavec::chunk(v, i, size).size());
  std::printf("\n");
}

static void threads() {
  std::vector<int> v(1000);
  std::iota(v.begin(), v.end(), 0);
  {
    std::vector<std::thread> team;
    for (const auto part : weavec::chunks(v, 300))
      team.emplace_back([part] { add(part, 1); });
    for (auto &each : team)
      each.join();
  }
  {
    std::vector<std::thread> team;
    const std::size_t size = v.size() / 4;
    for (std::size_t i = 0; i < 4; ++i)
      team.emplace_back(add, weavec::chunk(v, i, size), static_cast<int>(i));
    for (auto &each : team)
      each.join();
  }
  {
    std::vector<std::thread> team;
    const std::size_t size = v.size() / 3;
    for (std::size_t i = 0; i < 3; ++i) {
      const std::size_t begin = i * size;
      const std::size_t end = i + 1 == 3 ? v.size() : begin + size;
      team.emplace_back([part = std::span(v).subspan(begin, end - begin)] { add(part, 1); });
    }
    for (auto &each : team)
      each.join();
  }
  auto [low, high] = weavec::split_at(v, 500);
  std::thread other([low] { add(low, 1); });
  add(high, 1);
  other.join();
  std::printf("%d %d %d\n", v[0], v[999], std::accumulate(v.begin(), v.end(), 0));
}

int main(int argc, char **argv) {
  const std::string_view what = argc > 1 ? argv[1] : "fine";
  std::vector<int> v(10);
  if (what == "split") {
    // (One element more than there are.)
    const auto parts = weavec::split_at(v, v.size() + 1);
    std::printf("%d\n", parts.first[10]);
    return 0;
  }
  if (what == "past") {
    std::printf("%d\n", weavec::chunk(v, 3, 3)[1]);
    return 0;
  }
  // CHECK: 3: 4 4 2 | 4 4 2 0 0
  sizes(v, 4);
  // CHECK-NEXT: 2: 5 5 | 5 5 0 0 0
  sizes(v, 5);
  // CHECK-NEXT: 10: 1 1 1 1 1 1 1 1 1 1 | 1 1 1 1 1
  sizes(v, 0);
  // CHECK-NEXT: 1: 10 | 10 0 0 0 0
  sizes(v, static_cast<std::size_t>(-1));
  // CHECK-NEXT: 0: | 0 0 0 0 0
  sizes({}, 3);
  // CHECK-NEXT: 2 3 9
  int raw[5] = {1, 2, 3, 4, 5};
  const auto [x, y] = weavec::split_at(raw, 2);
  y[0] = 9;
  std::printf("%zu %zu %d\n", x.size(), y.size(), raw[2]);
  // CHECK-NEXT: 3 1005 504000
  threads();
}
