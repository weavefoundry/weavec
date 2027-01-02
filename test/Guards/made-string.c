// RFC 0042 amendment 35: the string that `strdup` made is one where the function
// did nothing with it since but compare and read it: it goes into a member that
// is a string with no search for its end. What wrote to it is searched.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s --check-prefix=RUNS
// RUN: not --crash %t 1 2>&1 | FileCheck %s --check-prefix=SPOILED
// RUN: not --crash %t 1 2 2>&1 | FileCheck %s --check-prefix=FILLED
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct item {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED key;
};

// CHECK-LABEL: define {{.*}} @set.weavec.safe(
// CHECK: __weavec_rt_strdup_typed
// CHECK-NOT: __weavec_rt_convert_string
// CHECK: ret i32
__attribute__((noinline)) int set(struct item *m,
                                  const char *WEAVEC_NULL_TERMINATED key) {
  char *copy = key[0] ? strdup(key) : NULL;
  if (copy && copy[0] == '-')
    puts("an option");
  free(m->key);
  m->key = copy;
  return copy != NULL;
}

// CHECK-LABEL: define {{.*}} @name.weavec.safe(
// CHECK: __weavec_rt_strdup_typed
// CHECK-NOT: __weavec_rt_bound
// CHECK-NOT: __weavec_rt_convert_string
// CHECK: ret i32
__attribute__((noinline)) int name(struct item *m,
                                   const char *WEAVEC_NULL_TERMINATED key) {
  char *copy = strdup(key);
  if (!copy)
    return 0;
  free(m->key);
  m->key = copy;
  return 1;
}

// CHECK-LABEL: define {{.*}} @spoil.weavec.safe(
// CHECK: __weavec_rt_convert_string
__attribute__((noinline)) int spoil(struct item *m,
                                    const char *WEAVEC_NULL_TERMINATED key) {
  char *copy = strdup(key);
  if (!copy)
    return 0;
  size_t n = strlen(copy);
  copy[n] = 'x';
  free(m->key);
  // SPOILED: weavec: unterminated-string at {{.*}}made-string.c:[[@LINE+1]]:
  m->key = copy;
  return 1;
}

__attribute__((noinline)) static void
cover(char *WEAVEC_COUNTED_BY(n) text, size_t n) {
  for (size_t i = 0; i < n; i++)
    text[i] = 'x';
}

// CHECK-LABEL: define {{.*}} @fill.weavec.safe(
// CHECK: __weavec_rt_convert_string
__attribute__((noinline)) int fill(struct item *m,
                                   const char *WEAVEC_NULL_TERMINATED key) {
  char *copy = strdup(key);
  if (!copy)
    return 0;
  cover(copy, 16);
  free(m->key);
  // FILLED: weavec: unterminated-string at {{.*}}made-string.c:[[@LINE+1]]:
  m->key = copy;
  return 1;
}

int main(int argc, char **argv) {
  struct item m = {0};
  set(&m, "-hello");
  // RUNS: an option
  // RUNS-NEXT: -hello
  puts(m.key ? m.key : "none");
  if (argc == 2)
    spoil(&m, "fifteen letters");
  if (argc == 3)
    fill(&m, "fifteen letters");
  free(m.key);
}
