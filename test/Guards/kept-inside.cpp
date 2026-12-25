// RFC 0048 (amendments 20 and 21): an object that says it keeps its own
// address, in the bytes of a `std::array` or a short string or in a struct,
// lives in typed memory when it is a local: a pointer into it that is left
// reads the object's own block, zeroed, and not the frame another call wrote.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -w %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe -fweavec-safe-checks=bounds -w %s -o %t && %t | FileCheck %s
#include <array>
#include <cstdio>
#include <memory>
#include <string>
#include <weavec.h>

struct Number {
  const int *at = nullptr;
};
struct Cells {
  std::array<int, 4> cells{1, 2, 3, 4};
  const int *at = nullptr;
  Number number;
  void set() WEAVEC_ESCAPES {
    at = &cells[1];
    number = Number{&cells[2]};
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
  std::printf("%d\n", smash(0));
  // CHECK: 0
  std::printf("%d %d %d\n", *one->at, *one->number.at, *two->at);
  // CHECK-NEXT: 0 0 0
}
