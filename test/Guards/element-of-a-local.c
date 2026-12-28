// RFC 0072: a local whose address goes into an element or a member that is
// WEAVEC_BORROWED, of an object that its function was given, stands on the
// heap, and so does one a part of which an out parameter was given. Read after
// the function returned, it stops the program in a checked build; in a fast one
// it may be read as zero, and never as what came after it.
// RUN: %weavec_cc -fweavec-safe -O0 %s -o %t.O0
// RUN: %weavec_cc -fweavec-safe -O2 %s -o %t.O2
// RUN: not --crash %t.O0 slice 2>&1 | FileCheck %s
// RUN: %t.O2 slice > %t.slice 2>&1 || true
// RUN: FileCheck %s --check-prefix=FAST < %t.slice
// RUN: not --crash %t.O0 set 2>&1 | FileCheck %s
// RUN: %t.O2 set > %t.set 2>&1 || true
// RUN: FileCheck %s --check-prefix=FAST < %t.set
// RUN: not --crash %t.O0 push 2>&1 | FileCheck %s
// RUN: %t.O2 push > %t.push 2>&1 || true
// RUN: FileCheck %s --check-prefix=FAST < %t.push
// RUN: not --crash %t.O0 store 2>&1 | FileCheck %s
// RUN: %t.O2 store > %t.store 2>&1 || true
// RUN: FileCheck %s --check-prefix=FAST < %t.store
// RUN: not --crash %t.O0 inside 2>&1 | FileCheck %s
// RUN: %t.O2 inside > %t.inside 2>&1 || true
// RUN: FileCheck %s --check-prefix=FAST < %t.inside
// RUN: not --crash %t.O0 deep 2>&1 | FileCheck %s
// RUN: %t.O2 deep > %t.deep 2>&1 || true
// RUN: FileCheck %s --check-prefix=FAST < %t.deep
// CHECK: weavec: {{heap-use-after-free|pointer-out-of-bounds}} at {{.*}}element-of-a-local.c:
// FAST: {{^read 0$|weavec: (heap-use-after-free|pointer-out-of-bounds) at .*element-of-a-local.c:}}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *next;
  int value;
};
struct slice {
  const char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(length) text;
  size_t length;
};
struct slices {
  struct slice *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) items;
  size_t count;
};
struct queue {
  struct node *WEAVEC_BORROWED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) items;
  size_t cap;
};
struct entry {
  const char *error;
  char text[8];
};
#define APART __attribute__((noinline)) static

APART void slice(struct slices *o) {
  char b[4] = "abc";
  struct slice *items = calloc(1, sizeof *items);
  if (!items)
    return;
  items[0] = (struct slice){b, 4};
  free(o->items);
  *o = (struct slices){items, 1};
}
APART void set(struct node *WEAVEC_BORROWED *a, struct node *WEAVEC_KEPT_BY(a) n) {
  *a = n;
}
APART void give(struct node *WEAVEC_BORROWED *a) {
  struct node l = {0, 42};
  set(a, &l);
}
APART void push(struct queue *q, struct node *WEAVEC_KEPT_BY(q) n) {
  if (q->cap)
    q->items[0] = n;
}
APART void pushes(struct queue *q) {
  struct node l = {0, 43};
  push(q, &l);
}
APART void stores(struct queue *q) {
  struct node l = {0, 44};
  if (q->cap)
    q->items[0] = &l;
}
APART void inside(struct entry *e, const char **out) { *out = e->text; }
APART void deeper(struct entry *e, const char **out) { inside(e, out); }
APART void in_member(struct entry *to) {
  struct entry local = {0, "abc"};
  inside(&local, &to->error);
}
APART void in_parameter(const char **to) {
  struct entry local = {0, "abc"};
  deeper(&local, to);
}
APART int smash(void) {
  volatile int x[64];
  for (int i = 0; i < 64; i++)
    x[i] = 99;
  return x[5];
}

int main(int argc, char **argv) {
  const char *what = argc > 1 ? argv[1] : "";
  int got = 0;
  struct slices s = {0};
  struct queue q = {calloc(4, sizeof(struct node *)), 4};
  if (!q.items)
    return 1;
  if (!strcmp(what, "slice")) {
    slice(&s);
    smash();
    got = s.count ? s.items[0].text[0] : 0;
  } else if (!strcmp(what, "set")) {
    struct node *n = NULL;
    give(&n);
    smash();
    got = n ? n->value : 0;
  } else if (!strcmp(what, "push")) {
    pushes(&q);
    smash();
    got = q.items[0]->value;
  } else if (!strcmp(what, "store")) {
    stores(&q);
    smash();
    got = q.items[0]->value;
  } else if (!strcmp(what, "inside")) {
    struct entry e = {0};
    in_member(&e);
    smash();
    got = e.error[0];
  } else {
    const char *p = NULL;
    in_parameter(&p);
    smash();
    got = p[0];
  }
  fprintf(stderr, "read %d\n", got);
  free(q.items);
  free(s.items);
  return 0;
}
