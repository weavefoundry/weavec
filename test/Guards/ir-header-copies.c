// RFC 0048 amendment 29: glibc's fortified 'memcpy' is a function in its header,
// whose own guards stood in the caller beside the caller's comparisons. A call
// whose arguments were all compared is the copy itself: no shadow is read, and
// a loop keeps its value in a register.
//
// REQUIRES: host-linux
// RUN: %weavec_cc -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <weavec.h>
// CHECK-LABEL: define {{.*}}@words.weavec.safe(
// CHECK-NOT: __weavec_rt_shadow
// CHECK-NOT: call {{.*}}@memcpy(
// CHECK: call {{.*}}@__weavec_rt_bounds_fail(
// CHECK-NOT: __weavec_rt_shadow
// CHECK: load i64, ptr
// CHECK: ret i64
uint64_t words(const uint8_t *WEAVEC_COUNTED_BY(len) data, size_t len) {
  uint64_t sum = 0;
  for (size_t i = 0; i + 8 <= len; i += 8) {
    uint64_t word;
    memcpy(&word, data + i, 8);
    sum += word;
  }
  return sum;
}
// CHECK-LABEL: define {{.*}}@fill.weavec.safe(
// CHECK-NOT: __weavec_rt_shadow
// CHECK: call void @llvm.memset
// CHECK-NOT: __weavec_rt_shadow
// CHECK: ret void
void fill(uint8_t *WEAVEC_COUNTED_BY(len) data, size_t len, size_t n) {
  memset(data, 7, n);
}
