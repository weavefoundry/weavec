// RFC 0045 amendment 23: the copies of strings that the C library allocates
// are typed as blocks of char, from the string's pool.
// RUN: %weavec_cc -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full -S -emit-llvm %s -o - | FileCheck %s --check-prefix=FULL
// RUN: %weavec_cc -O2 -fweavec-safe -DMAIN %s -o %t
// RUN: env WEAVEC_RT_STATS=1 %t 2>&1 | FileCheck %s --check-prefix=RUNS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

// CHECK-LABEL: define {{.*}} @named.weavec.safe(
// CHECK-DAG: @__weavec_rt_strdup_typed(ptr {{.*}}, ptr {{.*}}@__weavec.type{{[.0-9]*}})
// CHECK-DAG: @__weavec_rt_strndup_typed(ptr {{.*}}, i64 {{.*}}, ptr {{.*}}@__weavec.type{{[.0-9]*}})
// FULL-LABEL: define {{.*}} @named{{.*}}(
// FULL-NOT: _typed(
// FULL: ret ptr
char *WEAVEC_OWNED named(const char *s, int all) {
  return all ? strdup(s) : strndup(s, 4);
}

#ifdef MAIN
int main(void) {
  size_t bytes = 0;
  for (int i = 0; i < 1000; i++) {
    char *copy = named("a string", i % 2);
    if (copy)
      bytes += strlen(copy);
    free(copy);
  }
  // RUNS-DAG: 6000
  printf("%zu\n", bytes);
  // RUNS-DAG: 1000 typed allocations
  // RUNS-DAG: 1000 releases to a pool
  return 0;
}
#endif
