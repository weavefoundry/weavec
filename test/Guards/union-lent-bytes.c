// RFC 0054, amendment 56: a function that takes a `void *` and a size reads and
// writes the numbers of a tagged union, within the size it is given.
// RUN: %weavec_cc -std=gnu17 -g -O0 -fweavec-safe %s -o %t.zero && %t.zero | FileCheck %s --check-prefix=FINE
// RUN: %weavec_cc -std=gnu17 -g -O2 -fweavec-safe %s -o %t.fast && %t.fast | FileCheck %s --check-prefix=FINE
// RUN: %weavec_cc -std=gnu17 -g -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full && %t.full | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t.zero 4 9 2>&1 | FileCheck %s
// RUN: not --crash %t.fast 4 9 2>&1 | FileCheck %s
// RUN: not --crash %t.full 4 9 2>&1 | FileCheck %s
// FINE: 4 abcd
// FINE-NEXT: 3
// FINE-NEXT: end
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
enum { T_A = 1, T_D = 2, T_MX = 15 };
typedef struct record {
  uint16_t type;
  union {
    uint8_t a[4] WEAVEC_WHEN(T_A);
    double d WEAVEC_WHEN(T_D);
    struct {
      int k;
      char *WEAVEC_OWNED host;
    } mx WEAVEC_WHEN(T_MX);
  } u WEAVEC_TAGGED_BY(type);
} record;
static uint8_t out[64];
static size_t len;
static bool put(const void *WEAVEC_SIZED_BY(n) p, size_t n) {
  if (sizeof out - len < n)
    return false;
  memcpy(out + len, p, n);
  len += n;
  return true;
}
static void get(void *WEAVEC_SIZED_BY(n) p, size_t n) { memcpy(p, out, n); }
static double twice(const void *p) {
  const double *d = p;
  return *d * 2;
}
int main(int argc, char **argv) {
  record r = {.type = T_A};
  memcpy(r.u.a, "abcd", 4);
  if (r.type == T_A)
    put(r.u.a, 4);
  if (r.type == T_A)
    get(r.u.a, 4);
  printf("%zu %.4s\n", len, (const char *)out);
  r.type = T_D;
  r.u.d = 1.5;
  if (r.type == T_D)
    put(&r.u.d, sizeof r.u.d);
  if (r.type == T_D)
    printf("%g\n", twice(&r.u.d));
  record *h = calloc(1, sizeof *h);
  if (!h)
    return 1;
  h->type = T_A;
  if (h->type == T_A) {
    put(h->u.a, 4);
    get(h->u.a, 4);
  }
  if (argc > 1 && h->type == T_A)
    put(h->u.a, (size_t)atoi(argv[1]));
  free(h);
  // CHECK: weavec: pointer-out-of-bounds at {{.*}}union-lent-bytes.c:[[#]]{{(:[0-9]+)?}}: write of 9 bytes
  if (argc > 2 && r.type == T_D)
    get(&r.u.d, (size_t)atoi(argv[2]));
  puts("end");
}
