// RFC 0056 amendment 60, in C++: a call that may throw into a cleanup reaches
// the body too, and goes to the entry where an argument does not cover what the
// declaration says of it.
// RUN: split-file %s %t
// RUN: %weavec_cxx -std=c++20 -O2 -g -w -fweavec-safe -I%t %t/part.cpp %t/main.cpp -o %t/safe
// RUN: %t/safe 0 | FileCheck %t/main.cpp
// RUN: not --crash %t/safe 9 2>&1 | FileCheck %t/main.cpp --check-prefix=PAST
// RUN: %weavec_cxx -std=c++20 -O1 -fno-inline -g -w -fweavec-safe -I%t %t/part.cpp %t/main.cpp -o %t/calls
// RUN: %t/calls 0 | FileCheck %t/main.cpp
// RUN: not --crash %t/calls 9 2>&1 | FileCheck %t/main.cpp --check-prefix=PAST
// RUN: %weavec_cxx -std=c++20 -O2 -w -fweavec-safe -I%t -S -emit-llvm %t/main.cpp -o - | FileCheck %t/main.cpp --check-prefix=IR

//--- part.h
#include <stdexcept>
#include <string>
#include <weavec.h>
struct Item {
  int value;
  int other;
};
int sum(const int *WEAVEC_COUNTED_BY(n) items, int n);
int length(const char *WEAVEC_NULL_TERMINATED text);
Item *advance(Item *item);

//--- part.cpp
#include "part.h"
int sum(const int *WEAVEC_COUNTED_BY(n) items, int n) {
  int s = 0;
  for (int i = 0; i < n; ++i)
    s += items[i];
  if (s < 0)
    throw std::runtime_error("negative");
  return s;
}
int length(const char *WEAVEC_NULL_TERMINATED text) {
  int n = 0;
  while (text[n] != 0)
    ++n;
  if (n > 90)
    throw std::runtime_error("long");
  return n;
}
Item *advance(Item *item) {
  if (item->value == 7)
    throw std::runtime_error("seven");
  ++item->value;
  return item;
}

//--- main.cpp
#include "part.h"
#include <cstdio>
#include <cstdlib>
// IR-LABEL: define {{.*}}3run
// IR: invoke {{.*}}3sum{{.*}}.weavec.link.
// IR: ret i32
[[gnu::noinline]] int run(int n, int more, const char *WEAVEC_NULL_TERMINATED text) {
  const std::string name = "a name that is too long for the object itself";
  int items[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  if (n < 0)
    items[0] = -100;
  int total = 0;
  try {
    // PAST: weavec: {{(pointer-out-of-bounds|stack-buffer-overflow)}} at
    // PAST: #0 {{.*}} in sum(int const*, int) {{.*}}part.cpp:
    // PAST-NEXT: #1 {{.*}} in run(int, int, char const*) {{.*}}main.cpp:
    // PAST-NEXT: #2 {{.*}} in main {{.*}}main.cpp:
    // PAST-NOT: in main
    // PAST: in the frame of run(int, int, char const*) (thread T0)
    total += sum(items, (n < 0 ? -n : n) + more);
    total += length(text);
    Item item{n, 2};
    total += advance(&item)->value;
  } catch (const std::runtime_error &error) {
    std::printf("%s: %s\n", error.what(), name.c_str());
    return -1;
  }
  return total;
}
int main(int argc, char **argv) {
  // CHECK: 13
  std::printf("%d\n", run(3, 0, "abc"));
  // CHECK: negative: a name that is
  // CHECK: -1
  std::printf("%d\n", run(-3, 0, "abc"));
  // CHECK: seven: a name that is
  // CHECK: -1
  std::printf("%d\n", run(7, 0, "abc"));
  // CHECK: 18
  std::printf("%d\n", run(4, argc > 1 ? std::atoi(argv[1]) : 0, "abc"));
}
