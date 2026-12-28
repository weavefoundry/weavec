// A reference is made to an object: safe code that gives `a[i]` or `*p` to
// what takes a reference (a function, a lambda, a member, a `return`, a member
// function called on it) compares the index, or the pointer, there, since who
// holds the reference believes it (RFC 0048, amendment 31).
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t 0 3 | FileCheck %s --check-prefix=RIGHT
// RUN: not --crash %t 0 4 2>&1 | FileCheck %s
// RUN: not --crash %t 1 4 2>&1 | FileCheck %s
// RUN: not --crash %t 2 4 2>&1 | FileCheck %s
// RUN: not --crash %t 3 4 2>&1 | FileCheck %s
// RUN: not --crash %t 4 4 2>&1 | FileCheck %s
// RUN: not --crash %t 5 4 2>&1 | FileCheck %s
// RUN: not --crash %t 6 4 2>&1 | FileCheck %s
// RUN: not --crash %t 7 4 2>&1 | FileCheck %s
// RUN: not --crash %t 8 4 2>&1 | FileCheck %s
// RUN: not --crash %t 9 4 2>&1 | FileCheck %s
// RUN: not --crash %t 10 4 2>&1 | FileCheck %s
// RUN: %t 1 3 | FileCheck %s --check-prefix=RIGHT
// RUN: %t 2 3 | FileCheck %s --check-prefix=RIGHT
// RUN: %t 3 3 | FileCheck %s --check-prefix=RIGHT
// RUN: %t 4 3 | FileCheck %s --check-prefix=RIGHT
// RUN: %t 5 3 | FileCheck %s --check-prefix=RIGHT
// RUN: %t 6 3 | FileCheck %s --check-prefix=RIGHT
// RUN: %t 7 3 | FileCheck %s --check-prefix=RIGHT
// RUN: %t 8 3 | FileCheck %s --check-prefix=RIGHT
// RUN: %t 9 3 | FileCheck %s --check-prefix=RIGHT
// RUN: %t 10 3 | FileCheck %s --check-prefix=RIGHT
// CHECK: weavec: {{pointer-out-of-bounds|index-out-of-bounds|heap-buffer-overflow|stack-buffer-overflow}} at {{.*}}references-made.cpp
// RIGHT: 5
#include <array>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <tuple>
#include <vector>

struct Point {
  long x = 1;
  long y = 5;
  [[nodiscard]] long second() const { return y; }
};
struct Line {
  Point parts[4];
  long after[2] = {7, 7};
  Point &part(int index) { return parts[index]; }
};
struct Holder {
  const Point &point;
  Holder(const Point *points, int index) : point(points[index]) {}
};

[[gnu::noinline]] static long read(const Point &point) { return point.y; }

[[gnu::noinline]] static long run(int which, int index) {
  Point local[4];
  std::vector<Point> many(4);
  Line line;
  switch (which) {
  case 0:
    return read(local[index]);
  case 1: {
    const Point &named = local[index];
    return named.y;
  }
  case 2: {
    const auto body = [&point = local[index]] { return point.y; };
    return body();
  }
  case 3:
    return local[index].second();
  case 4:
    return line.part(index).y;
  case 5: {
    const Holder holder(local, index);
    return holder.point.y;
  }
  case 6: {
    const Point *each = many.data() + index;
    return read(*each);
  }
  case 7:
    return read(index > 3 ? line.parts[index] : line.parts[0]);
  case 8: {
    const auto [x, y] = std::tie(local[index].x, local[index].y);
    return y;
  }
  case 9: {
    const std::unique_ptr<Point[]> owned = std::make_unique<Point[]>(4);
    return owned[index].y;
  }
  case 10: {
    const std::shared_ptr<Point[]> shared = std::make_unique<Point[]>(4);
    return read(shared[index]);
  }
  default:
    return 0;
  }
}

int main(int argc, char **argv) {
  if (argc < 3)
    return 1;
  std::printf("%ld\n", run(std::atoi(argv[1]), std::atoi(argv[2])));
}
