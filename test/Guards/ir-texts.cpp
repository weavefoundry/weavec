// RFC 0050 amendment 13: a text that safe code gives the standard library is
// checked once, where it is given, and what the library reads of it and of its
// own objects is not checked again.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-checks=verify -S -emit-llvm %s -o - | FileCheck %s --check-prefix=VERIFY
#include <string>
#include <string_view>

// Two strings of the program's own: nothing to ask.
// CHECK-LABEL: define {{.*}}@{{_Z4same[^(]*}}(
// CHECK-NOT: call {{.*}}@__weavec_rt_
// CHECK: ret i1
bool same(const std::string &a, const std::string &b) { return a == b; }

// A text: its bound and its terminator, once; then the library's own calls.
// CHECK-LABEL: define {{.*}}@{{_Z5named[^(]*}}.weavec.safe(
// CHECK: call {{.*}}@__weavec_rt_bound(
// CHECK-NOT: call {{.*}}@__weavec_rt_{{(bound|range|strlen|mem)}}
// CHECK: ret i1
// VERIFY-LABEL: define {{.*}}@{{_Z5named[^(]*}}.weavec.safe(
// VERIFY: call {{.*}}@__weavec_rt_{{(range|mem|str)}}
bool named(const std::string &a, const char *text) { return a == text; }

int main() {
  std::string a = "a";
  return same(a, "ab") && named(a, "ab") ? 0 : 1;
}
