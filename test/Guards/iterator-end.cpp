// RFC 0074 §4: the end of a list, a map or a set is links in the container's
// own object. A safe function that reads an element through an iterator asks
// the runtime whether a node is there, in every mode.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t list 2>&1 | FileCheck %s
// RUN: not --crash %t map 2>&1 | FileCheck %s
// RUN: not --crash %t set 2>&1 | FileCheck %s
// RUN: not --crash %t reversed 2>&1 | FileCheck %s
// RUN: not --crash %t local 2>&1 | FileCheck %s
// RUN: not --crash %t erased 2>&1 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t.full list 2>&1 | FileCheck %s --check-prefix=FULL
// RUN: not --crash %t.full map 2>&1 | FileCheck %s --check-prefix=FULL
// RUN: not --crash %t.full local 2>&1 | FileCheck %s --check-prefix=FULL
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe %s -o %t.debug
// RUN: %t.debug | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t.debug map 2>&1 | FileCheck %s --check-prefix=FULL
//
// CHECK: weavec: iterator-end at {{.*}}iterator-end.cpp:{{[0-9]+(:[0-9]+)?}}: an iterator at the end of its container is read through (at 0x{{[0-9a-f]+}})
// (The place may be in the library, whose code asks in a checked build.)
// FULL: weavec: iterator-end at {{.*}}: an iterator at the end of its container is read through
// FINE: 74
#include <cstdio>
#include <cstring>
#include <list>
#include <map>
#include <memory>
#include <memory_resource>
#include <set>
#include <string>

struct Point {
  long x, y;
};
// Each container's end is followed by numbers that could be an element.
struct Tables {
  std::list<Point> points;
  long after = 1;
  std::map<int, std::string> names;
  long between = 2;
  std::set<long> ids;
  long last[4] = {3, 4, 5, 6};
};

[[gnu::noinline]] static long read(const Point &point) { return point.y; }
[[gnu::noinline]] static long read(const std::string &text) {
  return static_cast<long>(text.size());
}
// (What a function is given, no rule of the compiler knows.)
template <typename It> [[gnu::noinline]] static long at(It it) {
  if constexpr (requires { it->second; })
    return read(it->second);
  else if constexpr (requires { *it + 1; })
    return *it;
  else
    return read(*it);
}

// Nodes in a buffer, from an allocator that is not the heap's.
static long elsewhere() {
  alignas(16) char buffer[1024];
  std::pmr::monotonic_buffer_resource pool(buffer, sizeof buffer);
  std::pmr::list<Point> points(&pool);
  points.push_back({1, 2});
  std::pmr::map<int, Point> table(&pool);
  table[1] = {3, 4};
  return at(points.begin()) + at(table.begin());
}

int main(int argc, char **argv) {
  const char *which = argc > 1 ? argv[1] : "";
  auto tables = std::make_unique<Tables>();
  tables->points.push_back({1, 20});
  tables->names[1] = "one";
  tables->ids.insert(5);
  long sum = 0;
  if (std::strcmp(which, "list") == 0) {
    sum = at(tables->points.end());
  } else if (std::strcmp(which, "map") == 0) {
    sum = at(tables->names.find(9));
  } else if (std::strcmp(which, "set") == 0) {
    sum = at(tables->ids.upper_bound(5));
  } else if (std::strcmp(which, "reversed") == 0) {
    sum = at(tables->points.rend());
  } else if (std::strcmp(which, "local") == 0) {
    Tables here;
    here.names[1] = "one";
    sum = at(here.names.find(9));
  } else if (std::strcmp(which, "erased") == 0) {
    auto it = tables->names.begin();
    tables->names.clear();
    sum = at(it = tables->names.begin());
  } else {
    sum = at(tables->points.begin()) + at(std::prev(tables->points.end())) +
          at(tables->points.rbegin()) + at(tables->names.find(1)) +
          at(tables->ids.begin()) + elsewhere();
  }
  std::printf("%ld\n", sum);
}
