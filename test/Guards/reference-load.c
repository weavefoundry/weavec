// RFC 0043 §7 tested a reference a safe function loads from a field where
// it was loaded; RFC 0058 §9 removed the test. A reference into a released
// heap block now stops at its access's guard, with the access's own line,
// in the checked build and in guarded code; the fast build stores it with
// a mark (§3), so its release zeroes the block and keeps it from reuse
// until a sweep, and a fast unit believes the reference and reads the
// zeroed object. A unit not compiled with -fweavec-safe types no
// allocation: the block its safe code releases waits for a sweep as every
// untyped block does, unzeroed, and the reference reads its old bytes
// (amendment 8). A reference only compared or copied stops nowhere.
// RUN: %weavec_cc -O1 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --check-prefix=FAST
// RUN: %weavec_cc -O1 -fweavec-safe %s -o %t.fast
// RUN: %t.fast stale | FileCheck %s --check-prefix=STALE
// RUN: %weavec_cc -O1 -g -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: not --crash %t.full stale 2>&1 | FileCheck %s
// RUN: %weavec_cc -O1 -g %s -o %t
// RUN: %t
// RUN: %t stale 2>&1 | FileCheck %s --check-prefix=UNTYPED
// RUN: %weavec_cc -O1 -S -emit-llvm %s -o - | FileCheck %s --check-prefix=IR
#include <weavec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct item { int v; };
struct cache { struct item *last; };

WEAVEC_SAFE __attribute__((noinline)) void drop(struct item *WEAVEC_OWNED it) {
  free(it);
}
// (`free(it)` here would be an error: RFC 0043, amendment 223.)
WEAVEC_SAFE __attribute__((noinline)) void remember(struct cache *c) {
  struct item *it = calloc(1, sizeof *it);
  if (it == NULL)
    return;
  it->v = 6;
  c->last = it;
  drop(it);
}

// IR-NOT: __weavec_rt_reference_fail
// FAST-NOT: __weavec_rt_reference_fail
// FAST-LABEL: define {{.*}} @remember.weavec.safe(
// FAST: store i8 1
// FAST: ret
WEAVEC_SAFE __attribute__((noinline)) int recall(struct cache *c) {
  // CHECK: weavec: heap-use-after-free at {{.*}}reference-load.c:[[@LINE+2]]:{{[0-9]+}}: read of 4 bytes at 0x{{[0-9a-f]+}}
  // CHECK: is 0 bytes inside the 4-byte heap block {{(of type '[^']*' )?}}at 0x{{[0-9a-f]+}}; it was released
  return c->last->v;
}

WEAVEC_SAFE __attribute__((noinline)) int same(struct cache *c,
                                               struct item *it) {
  return c->last == it;
}

WEAVEC_GUARDED int main(int argc, char **argv) {
  struct cache c = {0};
  struct item kept = {3};
  c.last = &kept;
  if (recall(&c) != 3 || !same(&c, &kept))
    return 1;
  if (argc > 1 && strcmp(argv[1], "stale") == 0) {
    remember(&c);
    // STALE: recalled 0
    // UNTYPED: recalled 6
    printf("recalled %d\n", recall(&c));
    return 0;
  }
  return 0;
}
