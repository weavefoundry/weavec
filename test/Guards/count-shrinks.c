// RFC 0042, amendment 48: a count that only shrinks needs no pointer beside it;
// the program compares it with what it was.
//
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: not --crash %t 1 2>&1 | FileCheck %s --check-prefix=MORE
// RUN: %weavec_cc -std=gnu17 -fweavec-safe %s -o %t.O0 && %t.O0 | FileCheck %s
// RUN: not --crash %t.O0 1 2>&1 | FileCheck %s --check-prefix=MORE
// CHECK: 100 30
// CHECK-NEXT: no
// MORE: weavec: heap-buffer-overflow
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct b {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p;
  unsigned n;
};
void a4(struct b *b, unsigned k) {
  if (k < b->n)
    b->n = k;
}
void a5(struct b *b, unsigned k) { b->n = k < b->n ? k : b->n; }
void a6(struct b *b, unsigned k) { b->n = b->n - k; }
void a7(struct b *b, unsigned k) {
  if (b->p == NULL || k > b->n)
    return;
  b->n = k;
}
void a9(struct b *b) { b->n /= 2; }
int main(int argc, char **argv) {
  (void)argv;
  struct b b = {.p = NULL};
  char *p = malloc(100);
  if (p == NULL)
    return 1;
  b.p = p;
  b.n = 100;
  a4(&b, 200);
  printf("%u ", b.n);
  a4(&b, 90);
  a5(&b, 95);
  a5(&b, 80);
  a7(&b, 85);
  a7(&b, 70);
  a6(&b, 10);
  a9(&b);
  printf("%u\n", b.n);
  if (argc > 1)
    a6(&b, 200);
  printf("no\n");
  free(b.p);
}
