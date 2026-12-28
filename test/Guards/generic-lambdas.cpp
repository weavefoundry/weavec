// RFC 0054 amendment 48: what a generic lambda became is code of its function:
// its checked conversions ask the runtime, and the pointers that it indexes
// are compared with the bounds that are found. (The lambda as it is written is
// no code, and is not marked: its instances are.)
// RUN: %weavec_cxx -std=c++20 -fweavec-safe -O2 %s -o %t.fast
// RUN: %weavec_cxx -std=c++20 -fweavec-safe -O0 -fweavec-safe-checks=bounds %s -o %t.plain
// RUN: %t.fast | FileCheck %s --check-prefix=OK
// RUN: %t.plain | FileCheck %s --check-prefix=OK
// RUN: not --crash %t.fast cast 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --crash %t.plain cast 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --crash %t.fast nested 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --crash %t.fast template 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --crash %t.fast index 2>&1 | FileCheck %s --check-prefix=INDEX
// RUN: not --crash %t.plain index 2>&1 | FileCheck %s --check-prefix=INDEX
// OK: 6 7.5 6 6 7
// CAST: weavec: bad-cast at {{.*}}generic-lambdas.cpp:
// INDEX: weavec: pointer-out-of-bounds at {{.*}}generic-lambdas.cpp:
#include <cstdio>
#include <string_view>
#include <vector>

struct Base {
  virtual ~Base() = default;
  int a = 1;
};
struct A : Base {
  int x = 5;
};
struct B : Base {
  int y[40] = {};
};
template <class F, class T> auto apply(F f, T value) { return f(value); }

struct Holder {
  Base *b;
  int *p;
  // Two instances of one lambda.
  int down(int i) {
    return apply([&](const auto &k) { return static_cast<A *>(b)->x + k; }, i);
  }
  double down(double i) {
    const auto add = [&](const auto &k) { return static_cast<A *>(b)->x + k; };
    return apply(add, i) + apply(add, 0) - 5;
  }
  int nested(int i) {
    return apply(
        [&](const auto &k) {
          return apply(
              [&](const auto &j) { return static_cast<A *>(b)->x + j; }, k);
        },
        i);
  }
  template <class T> T within(T i) {
    return apply([&](const auto &k) { return static_cast<A *>(b)->x + k; }, i);
  }
  int at(int i) {
    return apply([&](auto k) { return p[k]; }, i);
  }
};

int main(int argc, char **argv) {
  const std::string_view what = argc > 1 ? argv[1] : "";
  A a;
  B b;
  std::vector<int> v(4, 7);
  Holder h{&a, v.data()};
  if (what == "index")
    return h.at(4);
  if (!what.empty())
    h.b = &b;
  if (what == "nested")
    return h.nested(1);
  if (what == "template")
    return h.within(1);
  const int first = h.down(1);
  std::printf("%d %g %d %d %d\n", first, h.down(2.5), h.nested(1), h.within(1),
              h.at(3));
  return 0;
}
