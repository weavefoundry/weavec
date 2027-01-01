// RFC 0042, amendment 44: numbers that are assigned between a pointer and its
// count leave them a pair: the new block is compared with the new count.
// RUN: %weavec_cc -O0 -std=gnu17 -fweavec-safe %s -o %t0
// RUN: %weavec_cc -O2 -std=gnu17 -fweavec-safe %s -o %t2
// RUN: %t0 | FileCheck %s --check-prefix=RIGHT
// RUN: %t2 | FileCheck %s --check-prefix=RIGHT
// RUN: not --crash %t0 b 2>&1 | FileCheck %s
// RUN: not --crash %t0 c 2>&1 | FileCheck %s
// RUN: not --crash %t0 i 2>&1 | FileCheck %s
// RUN: not --crash %t2 b 2>&1 | FileCheck %s
// RUN: not --crash %t2 c 2>&1 | FileCheck %s
// RUN: not --crash %t2 i 2>&1 | FileCheck %s
// RIGHT: 15
// CHECK: weavec: bounds-conversion at {{.*}}counted-pair-between.c:{{.*}} needs 208 bytes
// CHECK-NOT: no stop
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct gap {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) buf;
  size_t cap, start, end;
  int line[4];
  double ratio;
};
__attribute__((noinline)) void b(struct gap *g, size_t n, size_t say) {
  char *p = malloc(n);
  if (!p)
    abort();
  memset(p, 1, n);
  free(g->buf);
  g->buf = p;
  g->end = n - 1;
  g->start++;
  g->line[1] = 0;
  g->ratio *= 2;
  g->cap = say;
}
__attribute__((noinline)) void c(struct gap *g, size_t n, size_t say) {
  char *p = malloc(n);
  if (!p)
    abort();
  memset(p, 1, n);
  free(g->buf);
  g->cap = say;
  g->end = n - 1;
  g->buf = p;
}
__attribute__((noinline)) void i(struct gap *g, int *x, int k, size_t n,
                                 size_t say) {
  char *p = malloc(n);
  if (!p)
    abort();
  memset(p, 1, n);
  free(g->buf);
  g->buf = p;
  x[k] = 1;
  g->line[k] = k ? 1 : 2;
  g->cap = say;
}
int main(int argc, char **argv) {
  struct gap g = {0};
  int x[4] = {0};
  int s = 0;
  for (size_t n = 4; n < 200; n = n % 3 == 1 ? n * 3 : n / 2 + 60) {
    b(&g, n, n);
    s += g.buf[g.cap - 1];
    c(&g, n / 2, n / 2);
    s += g.buf[g.cap - 1];
    i(&g, x, (int)n % 4, n, n);
    s += g.buf[g.cap - 1];
    if (s > 50)
      break;
  }
  printf("%d\n", s);
  fflush(stdout);
  if (argc > 1) {
    size_t over = 8 + (size_t)argc * 100;
    if (*argv[1] == 'b')
      b(&g, 8, over);
    if (*argv[1] == 'c')
      c(&g, 8, over);
    if (*argv[1] == 'i')
      i(&g, x, 1, 8, over);
    printf("no stop\n");
  }
  free(g.buf);
}
