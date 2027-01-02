// Members of the C++ library that check nothing, however it is hardened: the
// number of a bucket, and the parts of a `std::valarray`. Safe code does not
// trust them, and they keep their guards in a fast build too (RFC 0045,
// amendment 30).
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s --check-prefix=RIGHT
// RUN: not --crash %t size 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t bucket 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t read 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t write 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t indexes 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: %if libstdcxx %{ not --crash %t assign 2>&1 | FileCheck %s --check-prefix=HEAP %}
// RUN: %weavec_cxx -std=c++20 -O1 -fweavec-safe -fweavec-safe-checks=full %s -o %t.f
// RUN: %t.f | FileCheck %s --check-prefix=RIGHT
// RUN: not --crash %t.f bucket 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t.f read 2>&1 | FileCheck %s --check-prefix=HEAP
// RIGHT: 34
// (libc++ checks some of these itself, and copies as many elements as there
// are in `assign`.)
// HEAP: weavec: {{heap-buffer-overflow|library-assertion}} at

#include <cstdio>
#include <string_view>
#include <unordered_set>
#include <valarray>

using Numbers = std::valarray<long>;

[[gnu::noinline]] static long sizes(const std::unordered_set<int> &set,
                                    std::size_t past) {
  std::size_t sum = 0;
  for (std::size_t i = 0; i < set.bucket_count() + past; ++i)
    sum += set.bucket_size(i);
  return static_cast<long>(sum);
}

[[gnu::noinline]] static long bucket(const std::unordered_set<int> &set,
                                     std::size_t past) {
  long sum = 0;
  for (std::size_t i = 0; i < set.bucket_count() + past; ++i)
    for (auto each = set.begin(i); each != set.end(i); ++each)
      sum += *each;
  return sum;
}

[[gnu::noinline]] static long read(const Numbers &from, std::size_t count) {
  const Numbers part = from[std::slice(0, count, 2)];
  return part.sum();
}

[[gnu::noinline]] static void write(Numbers &to, std::size_t count) {
  to[std::slice(1, count, 2)] = 5;
}

[[gnu::noinline]] static void
indexes(Numbers &to, const std::valarray<std::size_t> &which) {
  to[which] = 3;
}

[[gnu::noinline]] static void assign(Numbers &to, const Numbers &from,
                                     std::size_t count) {
  to[std::slice(0, count, 1)] = from;
}

int main(int argc, char **argv) {
  const std::string_view what = argc > 1 ? argv[1] : "";
  std::unordered_set<int> set{1, 2, 3};
  Numbers numbers(1, 6);
  const Numbers two(2, 2);
  if (what == "size")
    return static_cast<int>(sizes(set, 1));
  if (what == "bucket")
    return static_cast<int>(bucket(set, 1));
  if (what == "read")
    return static_cast<int>(read(numbers, 4));
  if (what == "write")
    write(numbers, 4);
  if (what == "indexes")
    indexes(numbers, {1, 6});
  if (what == "assign")
    assign(numbers, two, 3);
  write(numbers, 3);
  indexes(numbers, {0, 2});
  assign(numbers, two, 2);
  const Numbers sum = numbers + numbers;
  std::printf("%ld\n", sizes(set, 0) + bucket(set, 0) + read(numbers, 3) +
                           numbers.sum() + (sum[5] - sum[4]) - 7);
}
