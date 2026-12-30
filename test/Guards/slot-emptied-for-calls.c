// RFC 0043 amendment 234: a place whose block was released is filled again
// after calls that are given only numbers and text: it holds null while they
// run.
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe -fweavec-safe-checks=bounds %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct item {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
  int n;
};
static struct item *all;
static int count;
__attribute__((noinline)) static void
show(const char *WEAVEC_NULL_TERMINATED what) {
  for (int i = 0; i < count; i++) {
    const struct item *it = &all[i];
    printf("%s %s\n", what, it->name ? it->name : "(null)");
  }
}
__attribute__((noinline)) static char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED
dup2x(const char *WEAVEC_NULL_TERMINATED s, size_t n) {
  show("dup");
  char *p = malloc(n + 1);
  if (!p)
    abort();
  memset(p, *s, n);
  p[n] = 0;
  return p;
}
__attribute__((noinline)) void rename_it(struct item *it, int n) {
  free(it->name);
  show("after");
  it->name = NULL;
  it->n = n;
}
struct pair {
  struct item *WEAVEC_OWNED one;
  int k;
};
__attribute__((noinline)) struct item *WEAVEC_OWNED take_it(struct pair *p) {
  struct item *i = p->one;
  show("taking");
  p->one = NULL;
  return i;
}
int main(void) {
  static struct item table[2];
  table[0].name = dup2x("a", 3);
  table[1].name = dup2x("b", 3);
  all = table;
  count = 2;
  rename_it(&table[0], 4);
  free(table[1].name);
  table[1].name = NULL;
  struct pair p = {malloc(sizeof(struct item)), 1};
  if (!p.one)
    return 1;
  p.one->name = NULL;
  p.one->n = 0;
  struct item *t = take_it(&p);
  free(t->name);
  free(t);
  return 0;
}
// CHECK: after (null)
// CHECK-NEXT: after bbb
// CHECK-NEXT: taking (null)
// CHECK-NEXT: taking (null)
