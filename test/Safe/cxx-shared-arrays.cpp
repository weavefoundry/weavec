// `std::make_shared` of an array puts the counts in the block of the elements,
// where no bound that is found for the array ends: a safe function makes the
// array on its own (RFC 0045, amendment 31).
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <memory>
#include <vector>

struct Point {
  long x = 0;
};

long made(int index) {
  const auto points = std::make_shared<Point[]>(4); // expected-error {{'std::make_shared' keeps the counts in the block of the array, where an index past its end finds them [weavec-safe:not-modeled]}} expected-note {{make the array with 'std::make_unique', which a 'std::shared_ptr' of the array takes, or share a 'std::vector'}}
  return points[index].x;
}

long given(int index) {
  const std::shared_ptr<Point[]> points = std::make_unique<Point[]>(4);
  return points[index].x;
}

long fixed(int index) {
  const auto points = std::make_shared<Point[4]>();
  return points[index].x;
}

long single() { return std::make_shared<Point>()->x; }

std::size_t shared() {
  return std::make_shared<std::vector<Point>>(4)->size();
}
