// RFC 0056 amendment 75: a member that the code beside its struct steps, or
// compares with one that it steps, may stand where the array ends, with no
// declaration. It is compared where it is read through, copied to a member that
// is declared to point to an object, or passed to a function. The array is a
// member too: what follows it are the object's other members, which no shadow
// tells.
// RUN: %weavec_cc -std=gnu17 -O2 -w -fweavec-safe %s -o %t.0
// RUN: %t.0 2>&1 | FileCheck %s --implicit-check-not=weavec:
// RUN: not --crash %t.0 2 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 3 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 4 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 5 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 6 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 7 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 8 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: %weavec_cc -std=gnu17 -O0 -w -fweavec-safe %s -o %t.1
// RUN: %t.1 2>&1 | FileCheck %s --implicit-check-not=weavec:
// RUN: not --crash %t.1 2 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 3 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 4 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 5 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 6 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 7 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 8 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe-checks=full -w -fweavec-safe %s -o %t.2
// RUN: %t.2 2>&1 | FileCheck %s --implicit-check-not=weavec:
// RUN: not --crash %t.2 2 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 3 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 4 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 5 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 6 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 7 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 8 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-checks=verify -w -fweavec-safe %s -o %t.3
// RUN: %t.3 2>&1 | FileCheck %s --implicit-check-not=weavec:
// RUN: not --crash %t.3 2 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 3 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 4 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 5 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 6 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 7 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 8 2>&1 | FileCheck %s --check-prefix=STOP
// CHECK-COUNT-4: sum 6
// CHECK-COUNT-4: sum 3
// STOP: weavec: {{pointer-out-of-bounds|bounds-conversion}} at {{.*}}stepped-members.c:
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct slot {
  long key;
  long value;
  long more;
};
struct table {
  struct slot slots[4];
  long after[12];
};
struct cursor {
  const struct slot *WEAVEC_BORROWED at;
  const struct slot *WEAVEC_BORROWED end;
};
struct counted {
  const struct slot *WEAVEC_BORROWED at;
  size_t left;
};
struct keeps {
  const struct slot *WEAVEC_BORROWED slot;
};
static long next(struct cursor *it) {
  return (it->at++)->value;
}
static long next_counted(struct counted *it) {
  long value = it->at->value;
  it->at += 1;
  it->left--;
  return value;
}
static long value_of(const struct slot *slot) {
  return slot->value;
}
static struct cursor over(const struct slot *WEAVEC_COUNTED_BY(n)
                              slots WEAVEC_LIFETIMEBOUND,
                          size_t n) {
  struct cursor it = {slots, slots + n};
  return it;
}
static int run(int which, int turns) {
  long sum = 0;
  struct table *t = calloc(1, sizeof *t);
  if (!t)
    return 1;
  for (int i = 0; i < 4; i++)
    t->slots[i].value = i;
  struct cursor it = over(t->slots, 4);
  switch (which) {
  case 0:
    while (it.at != it.end)
      sum += next(&it);
    break;
  case 1: {
    struct counted by = {.at = t->slots, .left = 4};
    while (by.left)
      sum += next_counted(&by);
    break;
  }
  case 2:
    for (int i = 0; i < turns; i++)
      sum += next(&it);
    break;
  case 3: {
    struct counted by = {.at = t->slots, .left = 4};
    for (int i = 0; i < turns; i++)
      sum += next_counted(&by);
    break;
  }
  case 4:
    for (int i = 0; i < turns - 1; i++)
      it.at++;
    sum = value_of(it.at);
    break;
  case 5: {
    for (int i = 0; i < turns - 1; i++)
      it.at++;
    struct keeps kept = {it.at};
    sum = kept.slot->value;
    break;
  }
  case 6:
    it.at += turns - 1;
    sum = it.at->value;
    break;
  case 7: {
    for (int i = 0; i < turns - 1; i++)
      it.at++;
    struct slot copy = *it.at;
    sum = copy.value;
    break;
  }
  case 8:
    it.at += turns - 6;
    sum = it.at->value;
    break;
  }
  printf("sum %ld\n", sum);
  free(t);
  return 0;
}
int main(int argc, char **argv) {
  if (argc > 1)
    return run(atoi(argv[1]), 5);
  for (int i = 0; i < 8; i++)
    run(i, 4);
  return 0;
}
