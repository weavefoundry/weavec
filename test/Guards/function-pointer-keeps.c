// RFC 0069 §4: a local whose address goes to a function that keeps it, through
// a pointer whose type says so, is placed on the heap as one that is given to
// the function by its name.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t0 && not --crash %t0 2>&1 | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t2 && not --crash %t2 2>&1 | FileCheck %s
// CHECK: {{^}}42{{$}}
// CHECK: {{^}}9{{$}}
// CHECK: weavec: {{pointer-out-of-bounds|use-after-scope|use-after-return|heap-use-after-free}} at {{.*}}function-pointer-keeps.c
#include <stdio.h>
#include <weavec.h>
struct slot {
  int *at;
};
struct slot kept;
static void keep(struct slot *s, int *WEAVEC_ESCAPES p) { s->at = p; }
struct ops {
  void (*keep)(struct slot *, int *WEAVEC_ESCAPES);
};
static const struct ops ops = {keep};
__attribute__((noinline)) static void use(const struct ops *o) {
  int x = 42;
  o->keep(&kept, &x);
  printf("%d\n", x);
}
__attribute__((noinline)) static void other(void) {
  int a[4];
  for (int i = 0; i < 4; ++i)
    a[i] = 7 + i;
  printf("%d\n", a[2]);
}
int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0);
  use(&ops);
  other();
  printf("%d\n", *kept.at);
  return 0;
}
