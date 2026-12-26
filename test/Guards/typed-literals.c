// A counted pointer and its count in a compound literal, with a call between
// them: neither is checked against what the literal's memory held before
// (RFC 0042 §6, amendment 34).
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t0 && %t0 | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t2 && %t2 | FileCheck %s
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=full %s -o %tf \
// RUN:   && %tf | FileCheck %s
#include <stddef.h>
#include <stdio.h>
#include <weavec.h>

struct part {
  const int *WEAVEC_COUNTED_BY(n) in;
  int a;
  int *q;
  unsigned short n;
};
struct after {
  unsigned short n;
  int a;
  const int *WEAVEC_COUNTED_BY(n) in;
};

__attribute__((noinline)) static int same(int k) { return k; }
__attribute__((noinline)) static int last(const struct part *p) {
  return p->in[p->n - 1];
}
__attribute__((noinline)) static int lastAfter(const struct after *p) {
  return p->in[p->n - 1];
}

// The literals' memory is reused with a smaller array and a larger count.
__attribute__((noinline)) static int fill(int k) {
  static const int large[90] = {[89] = 1, [79] = 2};
  static const int small[3] = {[2] = 4};
  int sum = 0;
  for (int i = 0; i < k; i++) {
    const int *in = i % 2 == 0 ? large : small;
    const unsigned short n = i % 2 == 0 ? 90 : 3;
    sum += last(&(struct part){in, same(i), NULL, n});
    sum += lastAfter(&(struct after){n, same(i), in});
    struct part parts[2];
    parts[1] = (struct part){in, same(i), NULL, n};
    sum += last(&parts[1]);
  }
  return sum;
}

__attribute__((noinline)) static void dirty(void) {
  volatile unsigned char bytes[2000];
  for (int i = 0; i < 2000; i++)
    bytes[i] = 0xf2;
}

int main(void) {
  dirty();
  // CHECK: 30
  printf("%d\n", fill(4));
  return 0;
}
