// RFC 0063 amendment 12: with which results a function leaves a block in
// what a parameter points to, for a caller in another file.
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/m.c %t/r.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/r.c --check-prefix=R_C
// RUN: FileCheck %s --input-file=%t/r.h --check-prefix=R_H
// RUN: %weavec_cc -O1 -fno-weavec %t/m.c %t/r.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/m.c %t/r.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}-2-100{{$}}
// OUT-NEXT: {{^}}11{{$}}
// OUT-NEXT: {{^}}22{{$}}
// R_H: int r1(int a, struct v *WEAVEC_OWNED_IF(return >= 0) *out);
// R_C: int r1(int a, struct v *WEAVEC_OWNED_IF(return >= 0) *out) {
// R_C: int r2(int a, struct v *WEAVEC_OWNED_IF(return >= 0) *out) {
//--- r.h
struct v {
  int k;
};
int r1(int a, struct v **out);
int r2(int a, struct v **out);
//--- m.c
#include "r.h"
#include <stdio.h>
#include <stdlib.h>
int main(void) {
  for (int i = -2; i < 3; i++) {
    struct v *v;
    if (r1(i, &v) < 0)
      continue;
    printf("%d", v->k);
    free(v);
    if (r2(i, &v) < 0)
      continue;
    printf("%d\n", v->k);
    free(v);
  }
  return 0;
}
//--- r.c
#include "r.h"
#include <stdlib.h>
static struct v *mk(int k) {
  struct v *v = calloc(1, sizeof *v);
  if (v)
    v->k = k;
  return v;
}
int r1(int a, struct v **out) {
  *out = mk(a);
  return *out ? 0 : -1;
}
int r2(int a, struct v **out) {
  *out = NULL;
  if (a < 0)
    return -1;
  if (a) {
    struct v *l = mk(a);
    if (!l)
      return -1;
    *out = l;
    return 0;
  }
  return r1(a, out);
}
