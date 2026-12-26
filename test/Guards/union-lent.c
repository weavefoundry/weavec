// RFC 0054 amendment 35: a union that a call was lent does not change until the
// call returns: a new tag, a struct stored whole and a `memset` stop then.
// RUN: %weavec_cc -std=gnu17 -g -O0 -fweavec-safe %s -o %t.zero
// RUN: %weavec_cc -std=gnu17 -g -O2 -fweavec-safe %s -o %t.fast
// RUN: %weavec_cc -std=gnu17 -g -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.zero | FileCheck %s --check-prefix=OK
// RUN: %t.fast | FileCheck %s --check-prefix=OK
// RUN: %t.full | FileCheck %s --check-prefix=OK
// RUN: not --crash %t.zero tag 2>&1 | FileCheck %s --check-prefix=TAG
// RUN: not --crash %t.fast tag 2>&1 | FileCheck %s --check-prefix=TAG
// RUN: not --crash %t.full tag 2>&1 | FileCheck %s --check-prefix=TAG
// RUN: not --crash %t.zero whole 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: not --crash %t.fast whole 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: not --crash %t.fast bytes 2>&1 | FileCheck %s --check-prefix=BYTES
// RUN: not --crash %t.fast around 2>&1 | FileCheck %s --check-prefix=AROUND
// RUN: not --crash %t.fast deep 2>&1 | FileCheck %s --check-prefix=DEEP
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --check-prefix=IR
#include <stdio.h>
#include <string.h>
#include <weavec.h>

enum kind { NONE, NUMBER, PAIR, TREE };
struct pair {
  const char *WEAVEC_NULL_TERMINATED name;
  long value;
};
struct value {
  enum kind kind;
  union {
    long number[2] WEAVEC_WHEN(NUMBER);
    struct pair pair WEAVEC_WHEN(PAIR);
  } as WEAVEC_TAGGED_BY(kind);
};
struct box {
  int id;
  struct value value;
  struct value other;
};
static struct box box;
static const char *mode = "";

// The union changes only where nothing was lent of it.
// IR-LABEL: define {{.*}}@change{{.*}}(
// IR: @__weavec_rt_held
// IR: call void @__weavec_rt_lent_check(
void change(struct value *v, enum kind kind) {
  // TAG: weavec: union-member at {{.*}}union-lent.c:[[#@LINE+3]]:{{.*}}: a union changes while the call at {{.*}}union-lent.c:[[#%u,CALL:]] uses a member of it
  // DEEP: weavec: union-member at {{.*}}union-lent.c:[[#@LINE+2]]:{{.*}}: a union changes while the call at {{.*}}union-lent.c:[[#%u,CALL:]] uses a member of it
  // (The same value again changes nothing.)
  v->kind = kind;
}

static __attribute__((noinline)) long show(const struct pair *pair) {
  change(&box.other, NUMBER);
  change(&box.other, PAIR);
  change(&box.value, PAIR);
  if (strcmp(mode, "tag") == 0)
    change(&box.value, NUMBER);
  if (strcmp(mode, "whole") == 0) {
    struct value other = {.kind = NUMBER, .as.number = {65, 66}};
    // WHOLE: weavec: union-member at {{.*}}union-lent.c:[[#@LINE+1]]:{{.*}}: a union changes while the call at
    box.value = other;
  }
  if (strcmp(mode, "bytes") == 0)
    // BYTES: weavec: union-member at {{.*}}union-lent.c:[[#@LINE+1]]:{{.*}}: a union changes while the call at
    memset(&box.value, 0, sizeof box.value);
  if (strcmp(mode, "around") == 0) {
    struct box empty = {0};
    // AROUND: weavec: union-member at {{.*}}union-lent.c:[[#@LINE+1]]:{{.*}}: a union changes while the call at
    box = empty;
  }
  // (Beside what was lent.)
  memset(&box.other, 0, sizeof box.other);
  return pair->name[0] + pair->value;
}

// One of many that were lent, and many that were given back.
static long depth(struct value *v, int more);
static long inside(struct pair *pair, struct value *first, int more) {
  struct value next = {.kind = PAIR, .as.pair = {"n", more}};
  if (more == 0) {
    if (strcmp(mode, "deep") == 0)
      change(first, NUMBER);
    return pair->value;
  }
  long sum = 0;
  for (int i = 0; i < 2; ++i)
    sum += more % 16 == 0 || i == 0 ? depth(&next, more - 1) : 0;
  change(&next, NUMBER);
  return sum + next.as.number[0];
}
static struct value first = {.kind = PAIR, .as.pair = {"first", 1}};
static long depth(struct value *v, int more) {
  return inside(&v->as.pair, &first, more);
}

int main(int argc, char **argv) {
  if (argc > 1)
    mode = argv[1];
  change(&box.value, PAIR);
  box.value.as.pair = (struct pair){.name = "name", .value = 2};
  // OK: 112
  // OK-NEXT: 112
  // OK-NEXT: 64
  // OK-NEXT: 1 0
  for (int i = 0; i < 2; ++i)
    printf("%ld\n", show(&box.value.as.pair));
  printf("%ld\n", depth(&first, 100));
  // (Returned: the unions change again.)
  change(&box.value, NUMBER);
  first = box.value;
  printf("%d %ld\n", (int)first.kind, first.as.number[0]);
  return 0;
}
