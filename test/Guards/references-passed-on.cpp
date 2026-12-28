// RFC 0074 §3: a function believes that a reference it is given is to an
// object (RFC 0048), so what a function of the library returned and nobody
// checked is guarded where it is passed on: as an argument, as the object of a
// member function, and where it is returned or stored.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t argument 2>&1 | FileCheck %s
// RUN: not --crash %t object 2>&1 | FileCheck %s
// RUN: not --crash %t returned 2>&1 | FileCheck %s
// RUN: not --crash %t stored 2>&1 | FileCheck %s
// RUN: not --crash %t captured 2>&1 | FileCheck %s
// RUN: not --crash %t searched 2>&1 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O1 -fweavec-safe %s -o %t.o1
// RUN: %t.o1 | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t.o1 argument 2>&1 | FileCheck %s
// RUN: not --crash %t.o1 returned 2>&1 | FileCheck %s
//
// CHECK: weavec: heap-buffer-overflow at {{.*}}references-passed-on.cpp:{{[0-9]+(:[0-9]+)?}}:
// FINE: 14
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

struct Point {
  long x, y;
  [[gnu::noinline]] long height() const { return y; }
};
using It = std::vector<Point>::const_iterator;

[[gnu::noinline]] static long read(const Point &point) { return point.y; }
[[gnu::noinline]] static const Point &at(It it) { return *it; }
struct Holder {
  const Point &point;
};
[[gnu::noinline]] static long read(const Holder &holder) {
  return holder.point.y;
}
[[gnu::noinline]] static long argument(It it) { return read(*it); }
[[gnu::noinline]] static long object(It it) { return it->height(); }
[[gnu::noinline]] static long stored(It it) {
  const Holder holder{*it};
  return read(holder);
}
[[gnu::noinline]] static long captured(It it) {
  const Point &point = *it;
  auto get = [&point] { return point.y; };
  return read({0, get()});
}
[[gnu::noinline]] static It search(const std::vector<Point> &points, long x) {
  return std::find_if(points.begin(), points.end(),
                      [x](const Point &point) { return point.x == x; });
}

int main(int argc, char **argv) {
  const char *which = argc > 1 ? argv[1] : "";
  const std::vector<Point> points{{1, 2}, {3, 4}};
  long sum = 0;
  if (std::strcmp(which, "argument") == 0)
    sum = argument(points.end());
  else if (std::strcmp(which, "object") == 0)
    sum = object(points.end());
  else if (std::strcmp(which, "returned") == 0)
    sum = read(at(points.end()));
  else if (std::strcmp(which, "stored") == 0)
    sum = stored(points.end());
  else if (std::strcmp(which, "captured") == 0)
    sum = captured(points.end());
  else if (std::strcmp(which, "searched") == 0)
    sum = argument(search(points, 7));
  else
    sum = argument(points.begin()) + object(points.begin()) +
          read(at(points.begin())) + stored(points.begin()) +
          captured(points.begin()) + argument(search(points, 3));
  std::printf("%ld\n", sum);
}
