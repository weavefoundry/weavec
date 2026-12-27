// RFC 0056 amendment 60: a safe caller reaches the body of a safe function of
// another file, which its declaration does not say is safe, with the bounds it
// holds. What an argument does not cover is the entry's to report, and a
// function that is not safe, or that is declared otherwise, is called as it is.
// RUN: split-file %s %t
// RUN: %weavec_cc -std=gnu17 -O2 -w -fweavec-safe -I%t -c %t/part.c -o %t/part.o
// RUN: %weavec_cc -std=gnu17 -O2 -w -fweavec-safe -I%t -c %t/main.c -o %t/main.o
// RUN: %weavec_cc -std=gnu17 -O2 -w -I%t -c %t/part.c -o %t/guarded.o
// RUN: %weavec_cc %t/part.o %t/main.o -o %t/safe
// RUN: %weavec_cc %t/main.o %t/part.o -o %t/other
// RUN: %weavec_cc %t/guarded.o %t/main.o -o %t/mixed
// RUN: %t/safe fine | FileCheck %t/main.c --check-prefix=FINE
// RUN: %t/other fine | FileCheck %t/main.c --check-prefix=FINE
// RUN: %t/mixed fine | FileCheck %t/main.c --check-prefix=FINE
// RUN: env WEAVEC_RT_STATS=1 %t/safe fine 2>&1 | FileCheck %t/main.c --check-prefix=NONE
// RUN: not --crash %t/safe past 2>&1 | FileCheck %t/main.c --check-prefix=PAST
// RUN: not --crash %t/mixed past 2>&1 | FileCheck %t/main.c --check-prefix=PAST
// RUN: not --crash %t/safe null 2>&1 | FileCheck %t/main.c --check-prefix=NULL
// RUN: not --crash %t/safe index 2>&1 | FileCheck %t/part.c --check-prefix=INDEX
// The name of the body, which the file that defines it gives it and the caller
// defines weakly.
// RUN: %weavec_cc -std=gnu17 -O2 -w -fweavec-safe -I%t -S -emit-llvm %t/part.c -o - | FileCheck %t/part.c --check-prefix=PART
// RUN: %weavec_cc -std=gnu17 -O2 -w -fweavec-safe -I%t -S -emit-llvm %t/main.c -o - | FileCheck %t/main.c --check-prefix=MAIN
// RUN: %weavec_cc -std=gnu17 -O2 -w -fweavec-safe -fweavec-safe-checks=full -I%t -S -emit-llvm %t/main.c -o - | FileCheck %t/main.c --check-prefix=FULL

//--- part.h
#include <stddef.h>
#include <weavec.h>
struct pair {
  int first;
  int second;
};
long sum(const int *WEAVEC_COUNTED_BY(n) items, size_t n);
size_t length(const char *WEAVEC_NULL_TERMINATED text);
void swap(struct pair *pair);
// No bound: the body is given the one the caller holds.
long at(const int *items, size_t i);
void set(int *out, int value);

//--- part.c
#include "part.h"
// PART-DAG: @sum.weavec.link.{{[0-9A-F]+}} = hidden alias {{.*}}@sum.weavec.safe
// PART-DAG: @at.weavec.link.{{[0-9A-F]+}} = hidden alias {{.*}}@at.weavec.safe
long sum(const int *WEAVEC_COUNTED_BY(n) items, size_t n) {
  long total = 0;
  for (size_t i = 0; i < n; ++i)
    total += items[i];
  return total;
}
size_t length(const char *WEAVEC_NULL_TERMINATED text) {
  size_t n = 0;
  while (text[n] != 0)
    ++n;
  return n;
}
void swap(struct pair *pair) {
  const int first = pair->first;
  pair->first = pair->second;
  pair->second = first;
}
long at(const int *items, size_t i) {
  return items[i]; // INDEX: weavec: pointer-out-of-bounds at {{.*}}part.c:[[@LINE]]
}
void set(int *out, int value) { *out = value; }

//--- main.c
#include "part.h"
#include <stdio.h>
#include <string.h>
// MAIN-LABEL: define {{.*}}@run.weavec.safe(
// MAIN-DAG: call {{.*}}@sum.weavec.link.
// MAIN-DAG: call {{.*}}@at.weavec.link.
// MAIN: define weak hidden {{.*}}@sum.weavec.link.
// FULL-NOT: weavec.link
__attribute__((noinline)) static long run(size_t n, size_t i,
                                          const char *text) {
  const int items[6] = {1, 2, 3, 4, 5, 6};
  struct pair pair = {1, 2};
  swap(&pair);
  set(&pair.second, 5);
  // PAST: weavec: {{(pointer-out-of-bounds|stack-buffer-overflow)}} at {{.*}}part.c:
  // NULL: weavec: null-dereference at {{.*}}part.c:
  return sum(items, n) + at(items, i) + pair.first * 100 + pair.second * 1000 +
         (long)length(text);
}
int main(int argc, char **argv) {
  const char *what = argc > 1 ? argv[1] : "";
  const size_t n = strcmp(what, "past") == 0 ? 9 : 6;
  const size_t i = strcmp(what, "index") == 0 ? 7 : 5;
  // FINE: 5230
  // (`argv`, and the text whose length `length` looks for.)
  // NONE: runtime: 3 bounds found{{$}}
  // NONE-NOT: 'items'
  printf("%ld\n", run(n, i, strcmp(what, "null") == 0 ? NULL : "abc"));
  return 0;
}
