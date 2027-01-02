// What an algorithm of the library is given to read or write may lie past the
// end of the elements: the two iterators are of two containers, the second is
// past the end, or the comparison that a sort was given is no order (`<=`),
// which leads it out of the range. The library's code asks before it gives
// what an iterator is at to a function that believes its references (RFC 0045,
// amendment 28), and whether a node is there (RFC 0074 section 4), in a fast
// build and in a checked one.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s --check-prefix=RIGHT
// RUN: not --crash %t order 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t strings 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t projected 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t function 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t swap 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t each 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t sum 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t copy 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t second 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t remove 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t list 2>&1 | FileCheck %s --check-prefix=NODE
// RUN: not --crash %t map 2>&1 | FileCheck %s --check-prefix=NODE
// RUN: not --crash %t made 2>&1 | FileCheck %s --check-prefix=NODE
// RUN: %weavec_cxx -std=c++20 -O1 -fweavec-safe -fweavec-safe-checks=full %s -o %t.f
// RUN: %t.f | FileCheck %s --check-prefix=RIGHT
// RUN: not --crash %t.f order 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t.f swap 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t.f list 2>&1 | FileCheck %s --check-prefix=NODE
// RUN: not --crash %t.f map 2>&1 | FileCheck %s --check-prefix=NODE
// RIGHT: 143
// (libc++ checks some of these itself.)
// HEAP: weavec: {{heap-buffer-overflow at .*: (read|write) of|library-assertion at}}
// NODE: weavec: iterator-end at {{.*}}: an iterator at the end of its container is read through
#include <algorithm>
#include <cstdio>
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <numeric>
#include <set>
#include <string>
#include <string_view>
#include <vector>

struct Point {
  long x = 0;
  long y = 0;
};
struct Name {
  std::string text;
  long y = 0;
};
using Points = std::vector<Point>;
using Names = std::vector<Name>;
using At = Points::iterator;
using Node = std::list<long>::const_iterator;
using Entry = std::map<long, long>::const_iterator;

[[gnu::noinline]] static void order(Points &points) {
  std::sort(points.begin(), points.end(),
            [](const Point &a, const Point &b) { return a.y <= b.y; });
}
[[gnu::noinline]] static void strings(Names &names) {
  std::sort(names.begin(), names.end(),
            [](const Name &a, const Name &b) { return a.y <= b.y; });
}
[[gnu::noinline]] static void projected(Points &points) {
  std::ranges::sort(points, std::ranges::less_equal{}, &Point::y);
}
static bool notAbove(const Point &a, const Point &b) { return a.y <= b.y; }
[[gnu::noinline]] static void function(Points &points) {
  std::sort(points.begin(), points.end(), notAbove);
}
[[gnu::noinline]] static void swapped(At a, At b) { std::iter_swap(a, b); }
[[gnu::noinline]] static long each(At first, At last) {
  long sum = 0;
  std::for_each(first, last, [&](const Point &point) { sum += point.y; });
  return sum;
}
[[gnu::noinline]] static long sum(At first, At last) {
  return std::accumulate(first, last, 0L, [](long all, const Point &point) {
    return all + point.y;
  });
}
[[gnu::noinline]] static long copied(Names &names, long more) {
  Names out;
  std::copy(names.begin(), names.end() + more, std::back_inserter(out));
  return out.back().y;
}
[[gnu::noinline]] static bool second(At first, At last, At other) {
  return std::equal(first, last, other, [](const Point &a, const Point &b) {
    return a.y == b.y || b.y == 0;
  });
}
[[gnu::noinline]] static long removed(Names &names, long more) {
  return std::remove_if(names.begin(), names.end() + more,
                        [](const Name &name) { return name.y == 77; }) -
         names.begin();
}
[[gnu::noinline]] static long listed(Node first, Node last) {
  return std::accumulate(first, last, 0L);
}
[[gnu::noinline]] static long mapped(Entry first, Entry last) {
  return std::count_if(first, last,
                       [](const auto &entry) { return entry.second != 0; });
}
[[gnu::noinline]] static std::size_t made(Node first, Node last) {
  return std::set<long>(first, last).size();
}

struct Lists {
  std::list<long> one{1, 2};
  std::list<long> two{3};
  long other = 5;
  std::map<long, long> first{{1, 1}};
  std::map<long, long> next{{2, 2}};
  long more = 7;
};

int main(int argc, char **argv) {
  const std::string_view what = argc > 1 ? argv[1] : "";
  Points points(40, Point{.x = 1, .y = 1});
  points.shrink_to_fit();
  Names names(40, Name{.text = "one that is longer than the string", .y = 1});
  names.shrink_to_fit();
  const auto lists = std::make_unique<Lists>();
  if (what == "order")
    order(points);
  if (what == "strings")
    strings(names);
  if (what == "projected")
    projected(points);
  if (what == "function")
    function(points);
  if (what == "swap")
    swapped(points.end(), points.begin());
  if (what == "each")
    return static_cast<int>(each(points.begin(), points.end() + 1));
  if (what == "sum")
    return static_cast<int>(sum(points.begin(), points.end() + 1));
  if (what == "copy")
    return static_cast<int>(copied(names, 1));
  if (what == "second")
    return second(points.begin(), points.end(), points.begin() + 1) ? 1 : 0;
  if (what == "remove")
    return static_cast<int>(removed(names, 1));
  if (what == "list")
    return static_cast<int>(listed(lists->one.begin(), lists->two.end()));
  if (what == "map")
    return static_cast<int>(mapped(lists->first.begin(), lists->next.end()));
  if (what == "made")
    return static_cast<int>(made(lists->one.begin(), lists->two.end()));
  std::sort(points.begin(), points.end(),
            [](const Point &a, const Point &b) { return a.y < b.y; });
  swapped(points.begin(), points.end() - 1);
  std::printf("%ld\n",
              each(points.begin(), points.end()) +
                  sum(points.begin(), points.end()) + copied(names, 0) +
                  removed(names, 0) +
                  listed(lists->one.begin(), lists->one.end()) +
                  mapped(lists->first.begin(), lists->first.end()) +
                  static_cast<long>(
                      made(lists->two.begin(), lists->two.end())) +
                  std::ranges::count_if(points,
                                        [](const Point &p) { return p.y == 1; }) -
                  23);
}
