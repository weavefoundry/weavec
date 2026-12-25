// RFC 0048 (amendments 20 and 21): an object that says it keeps its own
// address, in the bytes of a `std::array` or a short string or in a struct,
// lives in typed memory when it is a local: a pointer into it that is left
// reads the object's own block, zeroed, and not the frame another call wrote.
// One to numbers is a position (RFC 0056, amendment 49), and stops.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -w %s -o %t && not --crash %t 2>&1 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe -fweavec-safe-checks=bounds -w %s -o %t && not --crash %t 2>&1 | FileCheck %s
#include <array>
#include <cstdio>
#include <memory>
#include <string>
#include <weavec.h>

struct Cell {
  int value;
};
struct Mark {
  const Cell *at = nullptr;
};
struct Cells {
  std::array<Cell, 4> cells{{{1}, {2}, {3}, {4}}};
  const Cell *at = nullptr;
  Mark mark;
  void set() WEAVEC_ESCAPES {
    at = &cells[1];
    mark = Mark{&cells[2]};
  }
};
struct Lexer {
  std::string source;
  const char *at = nullptr;
  void set(std::string s) WEAVEC_ESCAPES {
    source = std::move(s);
    at = source.data();
  }
};
[[gnu::noinline]] std::unique_ptr<Cells> cells() {
  Cells local;
  local.set();
  return std::make_unique<Cells>(local);
}
[[gnu::noinline]] std::unique_ptr<Lexer> lexer() {
  Lexer local;
  local.set("abc");
  return std::make_unique<Lexer>(std::move(local));
}
[[gnu::noinline]] int smash(int n) {
  std::array<int, 64> all{};
  for (int &each : all)
    each = 0x7a7a7a7a + n;
  int sum = 0;
  for (const int each : all)
    sum ^= each;
  return sum;
}
int main() {
  const auto one = cells();
  const auto two = lexer();
  std::fprintf(stderr, "%d\n", smash(0));
  // CHECK: 0
  std::fprintf(stderr, "%d %d\n", one->at->value, one->mark.at->value);
  // CHECK-NEXT: 0 0
  std::fprintf(stderr, "%d\n", *two->at);
  // CHECK-NEXT: weavec: pointer-out-of-bounds at {{.*}}kept-inside.cpp:[[@LINE-1]]:{{[0-9]+}}: read of 1 bytes at
  // CHECK: weavec: the bounds were found: the block was released
}
