// RFC 0074 §5: an iterator is known to be at an element only if it was compared
// with the end of its own container and no step can have gone past that. Each
// case here compares, and reads no element.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t jump 2>&1 | FileCheck %s
// RUN: not --crash %t two 2>&1 | FileCheck %s
// RUN: not --crash %t twice 2>&1 | FileCheck %s
// RUN: not --crash %t back 2>&1 | FileCheck %s
// RUN: not --crash %t other 2>&1 | FileCheck %s
// RUN: not --crash %t searched 2>&1 | FileCheck %s
// RUN: not --crash %t kept 2>&1 | FileCheck %s
// RUN: not --crash %t span 2>&1 | FileCheck %s
// RUN: not --crash %t advanced 2>&1 | FileCheck %s
// RUN: not --crash %t gone 2>&1 | FileCheck %s --check-prefix=GONE
//
// CHECK: weavec: {{heap-buffer-overflow|iterator-end}} at {{.*}}iterator-known.cpp:
// GONE: weavec: heap-use-after-free at {{.*}}iterator-known.cpp:
// FINE: 18
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <list>
#include <memory>
#include <span>
#include <vector>
#include <weavec.h>

struct Point {
  long x, y;
};
struct Tables {
  std::list<Point> list;
  long after[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  std::vector<Point> vector;
};
using ListAt = std::list<Point>::iterator;

// It changes the iterator through a reference that it keeps.
struct Stepper {
  ListAt &it;
  explicit Stepper(ListAt &WEAVEC_ESCAPES it) : it(it) {}
  [[gnu::noinline]] void step() const { ++it; }
};

// What it owns may change through a pointer that no function sees.
struct WEAVEC_ALIASED Node {
  std::vector<Point> points;
  std::vector<Node *> peers;
  [[gnu::noinline]] void shrink() {
    for (Node *peer : peers) {
      peer->points.clear();
      peer->points.shrink_to_fit();
      peer->points.push_back({7, 8});
    }
  }
  [[gnu::noinline]] long read() {
    const auto it = std::find_if(points.begin(), points.end(),
                                 [](const Point &p) { return p.x == 99; });
    shrink();
    return it != points.end() ? it->y : 0;
  }
};

static long fine(Tables &t) {
  long sum = 0;
  for (auto it = t.list.begin(); it != t.list.end(); ++it)
    sum += it->y;
  for (auto it = t.vector.begin(); it != t.vector.end(); ++it)
    sum += it->y;
  for (auto it = t.list.rbegin(); it != t.list.rend(); ++it)
    sum += it->y;
  return sum;
}

int main(int argc, char **argv) {
  auto t = std::make_unique<Tables>();
  for (long i = 0; i < 4; ++i) {
    t->list.push_back({i, i});
    t->vector.push_back({i, i});
  }
  t->vector.shrink_to_fit();
  const char *which = argc > 1 ? argv[1] : "";
  long sum = 0;
  if (std::strcmp(which, "jump") == 0) {
    auto it = t->vector.begin();
    it += 3 + argc;
    if (it != t->vector.end())
      sum = it->y;
  } else if (std::strcmp(which, "two") == 0) {
    for (auto it = t->vector.begin(); it != t->vector.end(); it += 3)
      sum += it->y;
  } else if (std::strcmp(which, "twice") == 0) {
    for (auto it = t->vector.begin(); it != t->vector.end(); ++it)
      if (it->y == 3)
        ++it;
  } else if (std::strcmp(which, "back") == 0) {
    auto it = t->vector.begin();
    if (it != t->vector.end() && --it != t->vector.end())
      sum = it->y;
  } else if (std::strcmp(which, "other") == 0) {
    std::list<Point> another{{1, 1}};
    if (const auto it = t->list.end(); it != another.end())
      sum = it->y;
  } else if (std::strcmp(which, "searched") == 0) {
    const auto from = t->vector.begin() + 3 + argc;
    const auto it = std::find_if(from, from + 1, [](const Point &) {
      return true;
    });
    if (it != t->vector.end())
      sum = it->y;
  } else if (std::strcmp(which, "kept") == 0) {
    auto it = t->list.begin();
    const Stepper stepper(it);
    if (it != t->list.end()) {
      for (int i = 0; i < 4; ++i)
        stepper.step();
      sum = it->y;
    }
  } else if (std::strcmp(which, "span") == 0) {
    std::span<Point> points(t->vector);
    auto it = points.begin();
    points = points.first(1);
    ++it;
    ++it;
    for (; it != points.end(); ++it)
      sum += it->y;
  } else if (std::strcmp(which, "advanced") == 0) {
    auto it = t->list.begin();
    if (it != t->list.end()) {
      std::advance(it, 4);
      sum = it->y;
    }
  } else if (std::strcmp(which, "gone") == 0) {
    auto a = std::make_unique<Node>();
    auto b = std::make_unique<Node>();
    a->points.push_back({1, 1});
    a->points.shrink_to_fit();
    b->peers.push_back(a.get());
    a->peers.push_back(a.get());
    sum = a->read();
  } else {
    sum = fine(*t);
  }
  std::printf("%ld\n", sum);
}
