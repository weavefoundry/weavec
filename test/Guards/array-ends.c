// RFC 0056 amendment 74, in C: an array of structs that is a member ends where
// the object's other members begin, which no shadow tells: a pointer to where
// it ends is compared where it is read through a pointer to a pointer, and
// where it is stored in an element or passed to a function. A pointer to a
// block that was released may be copied (`tasks[i] = tasks[--n]`), as long as
// nothing is read through it.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t
// RUN: %t 0 1 | FileCheck %s --check-prefix=RIGHT
// RUN: %t 1 1 | FileCheck %s --check-prefix=RIGHT
// RUN: %t 2 1 | FileCheck %s --check-prefix=RIGHT
// RUN: %t 3 1 | FileCheck %s --check-prefix=RIGHT
// RIGHT: 1
// RUN: not --crash %t 0 2 2>&1 | FileCheck %s --check-prefix=READ
// READ: weavec: pointer-out-of-bounds at {{.*}}array-ends.c:[[#@LINE+19]]:{{[0-9]+}}: read of 8 bytes at
// RUN: not --crash %t 1 2 2>&1 | FileCheck %s --check-prefix=KEPT
// RUN: not --crash %t 2 2 2>&1 | FileCheck %s --check-prefix=KEPT
// RUN: not --crash %t 3 2 2>&1 | FileCheck %s --check-prefix=KEPT
// KEPT: weavec: bounds-conversion at {{.*}}array-ends.c:{{.*}}: needs 16 bytes at
// RUN: %t 4 2 | FileCheck %s --check-prefix=COPIED
// COPIED: 3
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct part {
  long x;
  const long *y;
};
struct whole {
  struct part parts[2];
  long after[4];
};
__attribute__((noinline)) static long through(const struct part *const *p) {
  return *(*p)->y;
}
__attribute__((noinline)) static long given(const struct part *p) {
  return *p->y;
}

struct task {
  long id;
  long cost;
};
struct tasks {
  struct task *WEAVEC_OWNED *WEAVEC_OWNED items;
  struct task **WEAVEC_OWNED order;
  int count;
};
__attribute__((noinline)) static void finish(struct tasks *t, int i) {
  free(t->items[i]);
  t->items[i] = NULL;
  t->order[i] = t->order[t->count - 1];
  t->order[t->count - 1] = NULL;
  --t->count;
}
__attribute__((noinline)) static long copied(void) {
  struct tasks t = {calloc(4, sizeof *t.items), calloc(4, sizeof *t.order), 4};
  if (t.items == NULL || t.order == NULL)
    abort();
  for (int i = 0; i < 4; ++i) {
    t.items[i] = calloc(1, sizeof *t.items[i]);
    if (t.items[i] == NULL)
      abort();
    t.items[i]->id = i;
    t.order[i] = t.items[i];
  }
  finish(&t, 3);
  finish(&t, 1);
  long last = t.count + 1;
  for (int i = 0; i < 4; ++i)
    free(t.items[i]);
  free(t.items);
  free(t.order);
  return last;
}

static long run(int which, int n) {
  static const long one = 1;
  struct whole *w = calloc(1, sizeof *w);
  if (w == NULL)
    abort();
  for (int i = 0; i < 2; i++)
    w->parts[i].y = &one;
  w->after[1] = 0x414141414141;
  long result = 0;
  switch (which) {
  case 0: {
    const struct part *end = w->parts + n;
    result = through(&end);
    break;
  }
  case 1: {
    const struct part *ends[2] = {w->parts, w->parts + n};
    result = *ends[1]->y;
    break;
  }
  case 2:
    result = given(&w->parts[n]);
    break;
  case 3: {
    const struct part **kept = calloc(2, sizeof *kept);
    if (kept == NULL)
      abort();
    kept[1] = &w->parts[n];
    result = *kept[1]->y;
    free(kept);
    break;
  }
  default:
    result = copied();
    break;
  }
  free(w);
  return result;
}
int main(int argc, char **argv) {
  printf("%ld\n", run(argc > 1 ? atoi(argv[1]) : 0, argc > 2 ? atoi(argv[2]) : 2));
  return 0;
}
