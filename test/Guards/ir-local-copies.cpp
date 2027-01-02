// RFC 0054 amendment 44: a local whose address only a function of the library
// table is given needs no record, and `memcpy` into it from a parameter no test
// that the two overlap: it stays in a register. RFC 0045 amendment 25: what a
// loop reads of the object that a reference refers to, at an index that the
// loop bounds, has no guard.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

// CHECK-LABEL: define {{.*}}@_Z4load
// CHECK-NOT: @__weavec_rt_{{frame|overlap|type}}
// CHECK: ret i64
std::uint64_t load(std::span<const std::byte> bytes) {
  std::uint64_t value = 0;
  std::memcpy(&value, bytes.first(sizeof value).data(), sizeof value);
  return value;
}

using Page = std::array<std::byte, 4096>;
// CHECK-LABEL: define {{.*}}@_Z5apart
// CHECK-NOT: @__weavec_rt
// CHECK: ret i64
std::ptrdiff_t apart(const Page &a, const Page &b) {
  return std::mismatch(a.begin(), a.end(), b.begin()).first - a.begin();
}
