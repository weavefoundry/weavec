// RFC 0043, amendment 362: a struct with owners that '?:' chooses is moved
// from the one that was chosen, and the others are not looked at.
// RUN: %weavec_cc -O2 -g -fweavec-safe %s -o %t
// RUN: env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -O0 -g -fweavec-safe %s -o %t0
// RUN: env WEAVEC_RT_LEAKS=1 %t0 | FileCheck %s
// CHECK: 0 of 0; 5 of 2; 1
// CHECK-NEXT: 70 of 7; 70 of 7; 3
// CHECK-NEXT: 12 of 3; 5 of 2; 5
// CHECK-NEXT: 12 of 3; 12 of 3; 7
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct list {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) ids;
  int n;
};
struct query {
  struct list found;
};
static int evaluated;
static struct list make(int n) {
  struct list l = {malloc((size_t)n * sizeof(int)), n};
  if (!l.ids)
    abort();
  for (int i = 0; i < n; i++)
    l.ids[i] = i + n;
  evaluated++;
  return l;
}
static struct list pick(int c) { return c > 1 ? make(c) : c ? make(7) : (struct list){0}; }
static int sum(const struct list *l) {
  int s = 0;
  for (int i = 0; i < l->n; i++)
    s += l->ids[i];
  return s;
}
static void put(struct query *q, struct list a, struct list b, int c) {
  free(q->found.ids);
  q->found = (c & 1) ? a : b;
  free((c & 1) ? b.ids : a.ids);
}
int main(void) {
  struct query q = {{0}};
  for (int c = 0; c < 4; c++) {
    struct list r = c == 2 ? make(3) : pick(c);
    printf("%d of %d; ", sum(&r), r.n);
    put(&q, r, make(2), c);
    printf("%d of %d; %d\n", sum(&q.found), q.found.n, evaluated);
  }
  free(q.found.ids);
  return 0;
}
