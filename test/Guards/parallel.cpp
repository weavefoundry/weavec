// RFC 0075: each loop of <weavec/parallel.h> does what its serial form does,
// for sizes around the number of threads, in every kind of build, and gives its
// caller what a lambda throws once every thread has ended.
// RUN: %weavec_cxx %cxx_threads -std=c++20 -g -O2 -fweavec-safe %s -o %t.o2 && %t.o2 | FileCheck %s
// RUN: %weavec_cxx %cxx_threads -std=c++20 -g -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: %weavec_cxx %cxx_threads -std=c++20 -g -O2 -fweavec-safe -fweavec-checks=verify %s -o %t.v && %t.v | FileCheck %s
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <functional>
#include <numeric>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
#include <weavec/parallel.h>

static std::vector<int> numbers(std::size_t count) {
  std::vector<int> values(count);
  std::iota(values.begin(), values.end(), 1);
  // (Some order that is not sorted.)
  for (std::size_t i = 0; i < count; ++i)
    std::swap(values[i], values[i * 7919 % count]);
  return values;
}

static int wrong(std::size_t count) {
  int bad = 0;
  std::vector<int> values = numbers(count);
  const std::vector<int> before = values;

  weavec::parallel_for_each(values, [](int &value) { value *= 2; });
  for (std::size_t i = 0; i < count; ++i)
    bad += values[i] != before[i] * 2;

  const std::vector<std::string> names = weavec::parallel_map(
      before, [](int value) { return std::to_string(value); });
  bad += names.size() != count;
  for (std::size_t i = 0; i < names.size(); ++i)
    bad += names[i] != std::to_string(before[i]);

  // (`+` of strings: the order counts.)
  const std::string all = weavec::parallel_reduce(
      names, std::string(), [](const std::string &name) { return name + ","; });
  std::string expected;
  for (const std::string &name : names)
    expected += name + ",";
  bad += all != expected;

  std::atomic<std::size_t> sum = 0;
  weavec::parallel_for(count, [&sum](std::size_t i) { sum += i + 1; });
  bad += sum != count * (count + 1) / 2;

  for (const std::size_t size : {std::size_t{0}, std::size_t{3}, count}) {
    std::atomic<std::size_t> seen = 0;
    weavec::parallel_chunks(values, size,
                            [&seen](std::span<int> part) { seen += part.size(); });
    bad += seen != count;
  }

  // (With the number of the element, or of the part.)
  std::vector<std::size_t> places(count);
  weavec::parallel_for_each(
      places, [](std::size_t i, std::size_t &place) { place = i; });
  for (std::size_t i = 0; i < count; ++i)
    bad += places[i] != i;
  weavec::parallel_chunks(places, 7,
                          [](std::size_t part, std::span<std::size_t> those) {
                            for (std::size_t &place : those)
                              place -= part * 7;
                          });
  for (std::size_t i = 0; i < count; ++i)
    bad += places[i] != i % 7;
  const std::vector<std::size_t> sums = weavec::parallel_map(
      places, [](std::size_t i, std::size_t place) { return i + place; });
  for (std::size_t i = 0; i < count; ++i)
    bad += sums[i] != i + i % 7;

  std::vector<int> sorted = before;
  std::sort(sorted.begin(), sorted.end());
  std::vector<int> mine = before;
  weavec::parallel_sort(mine);
  bad += mine != sorted;
  weavec::parallel_sort(mine, std::greater<>());
  std::reverse(sorted.begin(), sorted.end());
  bad += mine != sorted;
  return bad;
}

static void thrown(int which) {
  std::vector<int> values = numbers(100);
  std::atomic<int> ended = 0;
  try {
    weavec::parallel_chunks(values, 10, [&ended, which](std::span<int> part) {
      if (which == 0 || part[0] == which)
        throw std::runtime_error("a part");
      ++ended;
    });
    std::puts("nothing thrown");
  } catch (const std::runtime_error &error) {
    // (A thread that has several parts leaves out those after it.)
    std::printf("%s, %s ended\n", error.what(),
                ended == 0 ? "none" : ended < 10 ? "others" : "all");
  }
}

int main() {
  const std::size_t threads = weavec::parallel_threads();
  int bad = 0;
  for (std::size_t count = 1; count <= 4 * threads + 1; ++count)
    bad += wrong(count);
  bad += wrong(10000);
  std::printf("%d wrong\n", bad); // CHECK: {{^}}0 wrong

  std::vector<int> none;
  weavec::parallel_for_each(none, [](int &value) { value = 1; });
  weavec::parallel_sort(none);
  weavec::parallel_for(0, [](std::size_t) { std::puts("a turn"); });
  const int zero = weavec::parallel_reduce(none, 0, std::identity());
  std::printf("%zu %d\n", weavec::parallel_map(none, std::identity()).size(),
              zero); // CHECK-NEXT: 0 0

  int array[5] = {1, 2, 3, 4, 5};
  weavec::parallel_for_each(array, [](int &value) { value += 1; });
  const std::array<int, 3> fixed = {1, 2, 3};
  std::printf("%d %d\n", array[4],
              weavec::parallel_reduce(fixed, 0, std::identity()));
  // CHECK-NEXT: 6 6

  thrown(numbers(100)[0]); // CHECK-NEXT: a part, others ended
  thrown(0);               // CHECK-NEXT: a part, none ended
  thrown(-1);              // CHECK-NEXT: nothing thrown

  int one = 0;
  int two = 0;
  weavec::parallel_invoke([&one] { one = 1; }, [&two] { two = 2; });
  std::printf("%d %d\n", one, two); // CHECK-NEXT: 1 2
}
