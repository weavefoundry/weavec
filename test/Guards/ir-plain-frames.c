// A local whose address only goes to the C library, through its `...` or
// beside one, stays on the stack; and one that the compiler itself takes the
// address of (RFC 0043 amendment 70's comparison) has no record.
// RUN: %weavec_cc -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

int handle(const char *line);

// CHECK-LABEL: define {{.*}} @number(
// CHECK-NOT: @__weavec_rt_take
// CHECK: ret i32
int number(int i) {
  char line[32];
  snprintf(line, sizeof line, "%d", i);
  return handle(line);
}

// CHECK-LABEL: define {{.*}} @shown(
// CHECK-NOT: @__weavec_rt_take
// CHECK: ret void
void shown(int i) {
  char line[32];
  line[0] = (char)i;
  line[1] = 0;
  printf("%s %d", line, i);
}

struct node {
  struct node *WEAVEC_OWNED next;
  int v;
};
struct list {
  struct node *WEAVEC_OWNED head;
};

// CHECK-LABEL: define {{.*}} @clear.weavec.safe(
// CHECK-NOT: @__weavec_rt_frame_push
// CHECK: ret void
void clear(struct list *l) {
  while (l->head) {
    struct node *n = l->head;
    l->head = n->next;
    free(n);
  }
}
