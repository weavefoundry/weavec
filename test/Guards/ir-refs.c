// RFC 0058 §3, §4, §6: a store of a pointer into memory marks the block it
// points into (a compare with the heap's marked range and a store of 1 to
// the map) before the store, in safe and guarded functions alike; an
// owner's link and a copy of a reference loaded from a reference member make
// no mark. A pointer kept in an array of the function is marked too
// (amendment 20).
// RUN: %weavec_cc -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
// RUN: %weavec_cc -O0 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --check-prefix=O0
#include <stdlib.h>
#include <weavec.h>

struct node {
  struct node *prev; // a reference
  int v;
};

struct slot {
  struct node *WEAVEC_OWNED held; // a link
};

struct cache {
  struct node *last; // a reference
  struct node *seen; // a reference
};

// CHECK-LABEL: define {{.*}} @put.weavec.safe(
// CHECK-NOT: store i8 1
// CHECK: store ptr %n, ptr %s
// CHECK-NOT: store i8 1
// CHECK: ret void
__attribute__((noinline)) void put(struct slot *s, struct node *WEAVEC_OWNED n) {
  free(s->held);
  s->held = n;
}

// CHECK-LABEL: define {{.*}} @back.weavec.safe(
// CHECK: [[OFFSET:%[0-9]+]] = sub i64 {{%[0-9]+}}, {{%[0-9]+}}
// CHECK-NEXT: [[IN:%[0-9]+]] = icmp ult i64 [[OFFSET]],
// CHECK-NEXT: br i1 [[IN]]
// CHECK: lshr i64 [[OFFSET]], 4
// CHECK: store i8 1, ptr
// CHECK: store ptr %p, ptr %n, {{.*}}!weavec.refs.member
// O0-LABEL: define {{.*}} @back.weavec.safe(
// O0: store i8 1, ptr
__attribute__((noinline)) void back(struct node *n, struct node *WEAVEC_ESCAPES p) {
  n->prev = p;
}

// CHECK-LABEL: define {{.*}} @copy.weavec.safe(
// CHECK-NOT: store i8 1
// CHECK: ret void
__attribute__((noinline)) void copy(struct cache *c) {
  c->seen = c->last;
}

// O0-LABEL: define {{.*}} @local.weavec.safe(
// O0: store i8 1, ptr
// O0-NOT: store i8 1
// O0: ret i32
__attribute__((noinline)) int local(struct node *WEAVEC_ESCAPES n) {
  struct node *held[2];
  held[0] = n;
  held[1] = n->prev;
  return held[0]->v + held[1]->v;
}

// CHECK-LABEL: define {{.*}} @global.weavec.safe(
// CHECK: store i8 1, ptr
// CHECK: store ptr %n, ptr @kept
struct node *kept;
__attribute__((noinline)) void global(struct node *WEAVEC_ESCAPES n) { kept = n; }

// CHECK-LABEL: define {{.*}} @guarded(
// CHECK: store i8 1, ptr
// CHECK: store ptr %p,
WEAVEC_GUARDED __attribute__((noinline)) void guarded(struct node *n, struct node *p) {
  n->prev = p;
}

struct cursor {
  const char *at; // a reference
  int *top;       // a reference
};

// Amendment 22: a pointer that was compared with the bounds of the one it was
// made from is into the same block, which that one marked.
// CHECK-LABEL: define {{.*}} @step.weavec.safe(
// CHECK-NOT: store i8 1
// CHECK: store ptr
// CHECK-NOT: store i8 1
// CHECK: ret void
__attribute__((noinline)) void step(struct cursor *c) { c->at++; }

// CHECK-LABEL: define {{.*}} @push.weavec.safe(
// CHECK-NOT: store i8 1
// CHECK: store ptr
// CHECK-NOT: store i8 1
// CHECK: ret void
__attribute__((noinline)) void push(struct cursor *c, int v) { *c->top++ = v; }

// One made from a parameter marks its block, once.
// CHECK-LABEL: define {{.*}} @set.weavec.safe(
// CHECK: store i8 1, ptr
// CHECK-NOT: store i8 1
// CHECK: store ptr
// CHECK-NOT: store i8 1
// CHECK: ret void
__attribute__((noinline)) void set(struct cursor *c, const char *WEAVEC_ESCAPES p, int n) {
  c->at = p + n;
}

struct item {
  struct item *WEAVEC_OWNED next;
  int v;
};
struct list {
  struct item *WEAVEC_OWNED first;
};
struct bag {
  struct item *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) items;
  size_t n;
};
void show(const struct item *n);

// Guarded code's arithmetic is compared with nothing.
// CHECK-LABEL: define {{.*}} @far(
// CHECK: store i8 1, ptr
// CHECK: ret void
WEAVEC_GUARDED __attribute__((noinline)) void far(struct cursor *c, long n) {
  c->at = (const char *)((unsigned long)c->at + n);
}

// Amendment 23: a store into a place that the rules know to be an owner,
// though no member says so, is a link's.
// CHECK-LABEL: define {{.*}} @append.weavec.safe(
// CHECK-NOT: store i8 1
// CHECK: ret void
__attribute__((noinline)) void append(struct list *l, struct item *WEAVEC_OWNED n) {
  struct item *WEAVEC_OWNED *link = &l->first;
  while (*link)
    link = &(*link)->next;
  *link = n;
}

// And an owner that a call borrows from below a pointer to const moved
// nowhere (RFC 0062 §5).
// CHECK-LABEL: define {{.*}} @each.weavec.safe(
// CHECK-NOT: store i8 1
// CHECK: ret void
__attribute__((noinline)) void each(const struct bag *b) {
  for (size_t i = 0; i < b->n; i++)
    show(b->items[i]);
}
