// RFC 0056 §2, §6: a safe function asks for the bound of a pointer with no
// declaration once for each arrival whose bound is needed, and not at all
// where it is not; the question leaves a loop that calls nothing; the body
// of a function with such a parameter takes `held`, the bounds its safe
// callers hold, last, and uses an element that is not zero in place of the
// question; a caller that holds a bound passes it, and one that holds none
// passes the array of zeros. `-fweavec-safe-bounds=declared` asks nothing
// and reads nothing of `held`, which the body still takes (its parameters
// follow from the declaration, so that units of either mode link).
// RUN: %weavec_cc -O2 -S -emit-llvm %s -o - | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe-bounds=declared -DDECLARED -S -emit-llvm %s -o - | FileCheck %s --check-prefix=DECLARED
#include <stddef.h>
#include <weavec.h>

struct node { struct node *next; int value; };
struct pair { int *left; int *right; };

#ifndef DECLARED
// No need: an access at a constant offset inside the first object.
// CHECK-LABEL: define {{.*}}i32 @second.weavec.safe(ptr {{.*}}%n,
// CHECK-NOT: __weavec_rt_bound
// CHECK: ret i32
WEAVEC_SAFE int second(const struct node *n) { return n->next->value; }

// Two needs of one arrival: one question, and none when the caller held
// the bound.
// CHECK-LABEL: define {{.*}}i32 @two.weavec.safe(ptr {{.*}}%p, i64 {{.*}}%i, i64 {{.*}}%j, ptr {{.*}}%weavec.held)
// CHECK: load i64, ptr %weavec.held
// CHECK: call {{.*}}@__weavec_rt_bound(ptr {{.*}}%p, ptr {{.*}}@__weavec.layout{{.*}}, ptr {{.*}}@__weavec.question
// CHECK-NOT: __weavec_rt_bound
// CHECK: ret i32
WEAVEC_SAFE __attribute__((noinline)) int two(const int *p, size_t i, size_t j) { return p[i] + p[j]; }

// One field read twice with nothing between that may write it: one
// question.
// CHECK-LABEL: define {{.*}}i32 @twice.weavec.safe(
// CHECK: call {{.*}}@__weavec_rt_bound(
// CHECK-NOT: __weavec_rt_bound
// CHECK: ret i32
WEAVEC_SAFE int twice(const struct pair *q, size_t i, size_t j) {
  int a = q->left[i];
  int b = q->left[j];
  return a + b;
}

// A loop that calls nothing: asked before it.
// CHECK-LABEL: define {{.*}}i64 @sum.weavec.safe(
// CHECK: entry:
// CHECK: call {{.*}}@__weavec_rt_bound(
// CHECK: {{^}}for.body
// CHECK-NOT: __weavec_rt_bound
// CHECK: ret i64
WEAVEC_SAFE __attribute__((noinline)) long sum(const int *p, size_t n) {
  long total = 0;
  for (size_t i = 0; i < n; i++)
    total += p[i];
  return total;
}

// A caller that holds the bound (an array it sees) passes it, and one that
// holds none (a pointer it only hands on) passes the zeros.
// CHECK-LABEL: define {{.*}}i32 @known(
// CHECK: %weavec.held{{.*}} = alloca [1 x { i64, i64 }]
// CHECK: call {{.*}}i32 @two.weavec.safe(ptr {{.*}}, i64 {{.*}}, i64 {{.*}}, ptr {{.*}}%weavec.held
// CHECK-NOT: __weavec_rt_bound
// CHECK: ret i32
WEAVEC_SAFE __attribute__((noinline)) int known(size_t i) {
  int four[4] = {1, 2, 3, 4};
  return two(four, i, 3);
}
// CHECK-LABEL: define {{.*}}i32 @handed.weavec.safe(ptr {{.*}}%p, i64 {{.*}}%i, ptr {{.*}}%weavec.held)
// CHECK-NOT: __weavec_rt_bound
// CHECK: load {{.*}}, ptr %weavec.held
// CHECK: call {{.*}}i32 @two.weavec.safe(ptr {{.*}}%p, i64 {{.*}}%i, i64 {{.*}}0, ptr {{.*}}%weavec.held{{[0-9]*}})
// CHECK: ret i32
WEAVEC_SAFE __attribute__((noinline)) int handed(const int *p, size_t i) { return two(p, i, 0); }

// One of two pointers that arrived has arrived: nothing is asked where it is
// returned (amendment 54). One that was stepped is checked.
struct buffer { char *own; char *lent; size_t offset; int lends; };
// CHECK-LABEL: define {{.*}}ptr @chosen.weavec.safe(
// CHECK-NOT: __weavec_rt_bound
// CHECK: ret ptr
WEAVEC_SAFE __attribute__((noinline)) char *chosen(const struct buffer *b WEAVEC_LIFETIMEBOUND) {
  return b->lends ? b->lent : b->own;
}
// CHECK-LABEL: define {{.*}}ptr @moved.weavec.safe(
// CHECK: __weavec_rt_bound
// CHECK: __weavec_rt_{{found|convert}}_fail
WEAVEC_SAFE __attribute__((noinline)) char *moved(const struct buffer *b WEAVEC_LIFETIMEBOUND) {
  return b->lends ? b->own + b->offset : b->own;
}

// The entry, which code that is not safe calls, holds nothing.
// CHECK-LABEL: define {{.*}}i32 @two(ptr {{.*}}, i64 {{.*}}, i64 {{.*}})
// CHECK: call {{.*}}i32 @two.weavec.safe(ptr {{.*}}, i64 {{.*}}, i64 {{.*}}, ptr {{.*}}@__weavec.held.none
#else
// DECLARED-NOT: __weavec_rt_bound
// DECLARED-LABEL: define {{.*}}i32 @second.weavec.safe(ptr {{.*}}%n, ptr {{.*}}%weavec.held)
// DECLARED-NOT: load {{.*}}%weavec.held
// DECLARED: ret i32
// DECLARED-LABEL: define {{.*}}i32 @counted
// DECLARED-NOT: weavec.held
WEAVEC_SAFE int second(const struct node *n) { return n->next->value; }
WEAVEC_SAFE int counted(const int *WEAVEC_COUNTED_BY(n) p, size_t n, size_t i) { return p[i]; }
#endif
