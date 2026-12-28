// RFC 0074 §4, §5: an element read through an iterator of a map asks whether a
// node is there, and its bytes are believed after that. Where the function
// compared the iterator with the end, nothing is asked or guarded.
// REQUIRES: libstdcxx
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full -S -emit-llvm %s -o - | FileCheck %s --check-prefix=FULL
#include <list>
#include <map>
#include <vector>

// CHECK-LABEL: define {{.*}}@_Z8receivedSt17_Rb_tree_iterator{{.*}}(
// CHECK: call void @__weavec_rt_element(
// CHECK-NOT: __weavec_rt_{{load|store|range}}
// CHECK: ret i64
long received(std::map<int, long>::iterator it) { return it->second; }

// CHECK-LABEL: define {{.*}}@_Z8compared
// CHECK-NOT: __weavec_rt_element
// CHECK: ret i64
// FULL-LABEL: define {{.*}}@_Z8compared
// FULL: call void @__weavec_rt_element(
long compared(const std::map<int, long> &m) {
  const auto it = m.find(3);
  return it == m.end() ? 0 : it->second;
}

// CHECK-LABEL: define {{.*}}@_Z5loops
// CHECK-NOT: __weavec_rt_
// CHECK: ret i64
long loops(const std::list<long> &l, const std::vector<long> &v) {
  long sum = 0;
  for (auto it = l.begin(); it != l.end(); ++it)
    sum += *it;
  for (auto it = v.cbegin(); it != v.cend(); it++)
    sum += *it;
  return sum;
}
