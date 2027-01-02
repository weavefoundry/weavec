// What a container's member function needs, and not every library asks for: an
// element of a `std::list`, a bit of a `std::vector<bool>`. libstdc++ checks
// neither, however it is hardened; safe code does (RFC 0045, amendment 29), in
// a fast build and in a checked one. A view that the library makes of an
// iterator and a count is checked where it is made (RFC 0050 section 2.3).
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s --check-prefix=RIGHT
// RUN: not --crash %t front 2>&1 | FileCheck %s --check-prefix=ASSERT
// RUN: not --crash %t back 2>&1 | FileCheck %s --check-prefix=ASSERT
// RUN: not --crash %t pop-front 2>&1 | FileCheck %s --check-prefix=ASSERT
// RUN: not --crash %t pop-back 2>&1 | FileCheck %s --check-prefix=ASSERT
// RUN: not --crash %t bit 2>&1 | FileCheck %s --check-prefix=ASSERT
// RUN: not --crash %t set 2>&1 | FileCheck %s --check-prefix=ASSERT
// RUN: not --crash %t pop-bit 2>&1 | FileCheck %s --check-prefix=ASSERT
// RUN: not --crash %t counted 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: %weavec_cxx -std=c++20 -O1 -fweavec-safe -fweavec-safe-checks=full %s -o %t.f
// RUN: %t.f | FileCheck %s --check-prefix=RIGHT
// RUN: not --crash %t.f front 2>&1 | FileCheck %s --check-prefix=ASSERT
// RUN: not --crash %t.f pop-back 2>&1 | FileCheck %s --check-prefix=ASSERT
// RUN: not --crash %t.f bit 2>&1 | FileCheck %s --check-prefix=ASSERT
// RUN: not --crash %t.f counted 2>&1 | FileCheck %s --check-prefix=HEAP
// RIGHT: 1105
// ASSERT: weavec: library-assertion at {{.*}}elements-needed.cpp:
// HEAP: weavec: heap-buffer-overflow at

#include <cstdio>
#include <list>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

struct Data {
  std::list<std::string> names;
  long between[4] = {5, 5, 5, 5};
  std::vector<bool> bits;
};

[[gnu::noinline]] static std::size_t front(const Data &data) {
  return data.names.front().size();
}

[[gnu::noinline]] static std::size_t back(const Data &data) {
  return data.names.back().size();
}

[[gnu::noinline]] static bool bit(const Data &data, std::size_t at) {
  return data.bits[at];
}

[[gnu::noinline]] static void set(Data &data, std::size_t at) {
  data.bits[at] = true;
}

[[gnu::noinline]] static long counted(const std::vector<long> &numbers,
                                      long count) {
  long sum = 0;
  for (const long number : std::views::counted(numbers.begin(), count))
    sum += number;
  return sum;
}

int main(int argc, char **argv) {
  const std::string_view what = argc > 1 ? argv[1] : "";
  auto data = std::make_unique<Data>();
  const std::vector<long> numbers(10, 100);
  if (what == "front")
    return static_cast<int>(front(*data));
  if (what == "back")
    return static_cast<int>(back(*data));
  if (what == "pop-front")
    data->names.pop_front();
  if (what == "pop-back")
    data->names.pop_back();
  if (what == "pop-bit")
    data->bits.pop_back();
  data->bits.assign(100, false);
  if (what == "bit")
    return bit(*data, 100) ? 1 : 0;
  if (what == "set")
    set(*data, 100);
  if (what == "counted")
    return static_cast<int>(counted(numbers, 11));
  data->names.push_back("one");
  data->names.push_back("of");
  set(*data, 99);
  std::size_t sum = front(*data) + back(*data);
  for (std::size_t i = 0; i < data->bits.size(); ++i)
    sum += bit(*data, i) ? 100 : 0;
  while (!data->names.empty())
    data->names.pop_back();
  data->bits.pop_back();
  std::printf("%ld\n", static_cast<long>(sum) + counted(numbers, 10));
}
