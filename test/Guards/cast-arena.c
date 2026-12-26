// RFC 0054 amendment 24: a piece of an arena of bytes is viewed as any type
// without a pointer, to the arena's end; as one with a pointer it is not.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.plain
// RUN: %t.fast && %t.full && %t.plain
// RUN: not --crash %t.fast past 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: not --crash %t.plain past 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: not --crash %t.fast link link 2>&1 | FileCheck %s --check-prefix=LINK
// RUN: not --crash %t.plain link link 2>&1 | FileCheck %s --check-prefix=LINK
#include <stddef.h>
#include <weavec.h>

struct point {
  int x;
  double y;
};
struct node {
  struct node *next;
};

static _Alignas(16) unsigned char arena[256];
static size_t used;
__attribute__((noinline)) static void *take(size_t size) {
  void *piece = &arena[used];
  used += (size + 15) & ~(size_t)15;
  return piece;
}
// (Of a unit that is compiled apart, the program says no more.)
__attribute__((noinline)) static void *same(void *p) { return p; }

int main(int argc, char **argv) {
  (void)argv;
  int *numbers = take(10 * sizeof *numbers);
  numbers[9] = 3;
  struct point *points = take(4 * sizeof *points);
  points[3].y = 4;
  if (argc == 2)
    // PAST: weavec: pointer-out-of-bounds at {{.*}}cast-arena.c:[[@LINE+1]]:
    points[argc * 8].x = 1;
  if (argc == 3) {
    // LINK: weavec: bad-cast at {{.*}}cast-arena.c:[[@LINE+1]]:{{.*}} is not a 'struct node'
    struct node *node = same(take(sizeof *node));
    return node->next != NULL;
  }
  return numbers[9] + (int)points[3].y != 7;
}
