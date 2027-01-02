// RFC 0050 amendments 14 and 15: a string's own text needs no search for its
// end, and what `std::format` is made of runs as trusted copies, its virtual
// functions too.
// REQUIRES: cxx-format
// RUN: %weavec_cxx -std=c++20 -O2 -w -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -w -fweavec-safe -fweavec-checks=verify -S -emit-llvm %s -o - | FileCheck %s --check-prefix=VERIFY
#include <cstring>
#include <format>
#include <string>

// CHECK-LABEL: define {{.*}}@{{_Z5order[^(]*}}(
// CHECK-NOT: @__weavec_rt_
// CHECK: call {{.*}}@strcoll(
// CHECK-NOT: @__weavec_rt_
// CHECK: ret i32
// VERIFY-LABEL: define {{.*}}@{{_Z5order[^(]*}}(
// VERIFY: call {{.*}}@__weavec_rt_
int order(const std::string &a, const std::string &b) {
  return strcoll(a.c_str(), b.c_str());
}

// (Of a pointer that nobody checked, the end is looked for.)
// CHECK-LABEL: define {{.*}}@{{_Z5other[^(]*}}.weavec.safe(
// CHECK: @__weavec_rt_
// CHECK: ret i32
int other(const std::string &a, const char *b) {
  return strcoll(a.c_str(), b);
}

// CHECK-LABEL: define {{.*}}@{{_Z4line[^(]*}}(
// CHECK-NOT: @__weavec_rt_{{(guard|range|strlen|bound)}}
// CHECK: ret void
std::string line(const std::string &name, int n) {
  return std::format("{}: {} {}", name, n, "x");
}
