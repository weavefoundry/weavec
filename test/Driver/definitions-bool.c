// RFC 0051 §5: the record writes a type in one way in every unit. Clang
// prints C's `bool` as `_Bool` until it has a diagnostic to consider, so one
// header gave two units two signatures. A function is named by its name, and
// its WeaveC annotations are shown as they are written.
// RUN: rm -rf %t && mkdir -p %t
// RUN: %weavec_cc -std=c17 -fweavec-safe -DDEFINES -c %s -o %t/a.o
// RUN: %weavec_cc -std=c17 -fweavec-safe -c %s -o %t/b.o
// RUN: %weavec_cc %t/a.o %t/b.o -o %t/prog && %t/prog
// A real difference is still one: `int` is not `bool`.
// RUN: %weavec_cc -std=c17 -fweavec-safe -DOTHER -c %s -o %t/b.o
// RUN: not %weavec_cc %t/a.o %t/b.o -o %t/prog 2>&1 | FileCheck %s
// CHECK-DAG: weavec-cc: error: 'odd' is declared differently in two safe units [weavec-safe:definition-mismatch]
// CHECK-DAG: note: here it is 'bool odd(int)' (
// CHECK-DAG: note: here it is 'int odd(int)' (
// CHECK-DAG: weavec-cc: error: 'copies' is declared differently in two safe units [weavec-safe:definition-mismatch]
// CHECK-DAG: note: here it is 'int * WEAVEC_OWNED WEAVEC_COUNTED_BY(n) copies(const int * WEAVEC_COUNTED_BY(n), size_t, bool)' (
// CHECK-DAG: note: here it is 'int * WEAVEC_OWNED copies(const int *, size_t, bool)' (
#include <stdbool.h>
#include <weavec.h>
#ifndef DEFINES
#include <stdlib.h>
#else
#include <stddef.h>
void *calloc(size_t, size_t);
#endif
#ifdef OTHER
int odd(int x);
int *WEAVEC_OWNED copies(const int *of, size_t n, bool twice);
#else
bool odd(int x);
int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n)
    copies(const int *WEAVEC_COUNTED_BY(n) of, size_t n, bool twice);
#endif
#ifdef DEFINES
static int half(int x) { return x / 2; }
bool odd(int x) { return half(x) * 2 != x; }
int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n)
    copies(const int *WEAVEC_COUNTED_BY(n) of, size_t n, bool twice) {
  int *copy = calloc(n, sizeof *copy);
  for (size_t i = 0; copy && i < n; ++i)
    copy[i] = twice ? 2 * of[i] : of[i];
  return copy;
}
#else
int main(void) {
  const int one[1] = {1};
  free(copies(one, 1, true));
  return odd(1) ? 0 : 1;
}
#endif
