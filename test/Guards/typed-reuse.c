// RFC 0045 §3, §9: in a program built from fast safe units, a block safe
// code releases is the next block of its type, at once. RFC 0050 (D3), RFC
// 0055 §2 (D2): until then the slot keeps the shadow of the object it held,
// in a program of Safe C as of Safe C++. RFC 0058 §7: a block whose pointer
// was stored in memory (here a global, by guarded code) is marked; its
// release zeroes it and it waits for a sweep, so a stale pointer to it
// reads the zeroed object and the next block of its type is another one.
// A block whose pointer was never stored is reused at once. The stale
// read (through guarded code) stops in both builds: the marked block's
// shadow says released until a sweep (in the fast build too, which adds
// its note). Built with -fweavec-safe-checks=full, every block waits for a
// sweep.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s --check-prefix=FAST
// RUN: not --crash %t stale 2>&1 | FileCheck %s --check-prefixes=FULLREPORT,STALE
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full | FileCheck %s --check-prefix=FULL
// RUN: not --crash %t.full stale 2>&1 | FileCheck %s --check-prefix=FULLREPORT
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  int v;
  long w;
};

struct node *WEAVEC_OWNED make(int v) {
  struct node *n = malloc(sizeof *n);
  if (n != NULL)
    n->v = v;
  return n;
}

void drop(struct node *WEAVEC_OWNED n) { free(n); }

// (Not inlined: the optimizer may otherwise fold the comparison with a
// released block's pointer, and drop the allocation it compares.)
static const struct node *kept;
WEAVEC_GUARDED __attribute__((noinline)) void keep(const struct node *n) {
  kept = n;
}
WEAVEC_GUARDED __attribute__((noinline)) int same(const struct node *n) {
  return n == kept;
}
WEAVEC_GUARDED int peek(void) { return kept->v; }
// (An address as a number, never stored: it marks nothing.)
WEAVEC_GUARDED __attribute__((noinline)) unsigned long
address(const struct node *n) {
  return (unsigned long)n;
}
WEAVEC_GUARDED int stale(int argc, char **argv, const char *mode) {
  return argc > 1 && strcmp(argv[1], mode) == 0;
}

int main(int argc, char **argv) {
  struct node *a = make(1);
  if (a == NULL)
    return 1;
  keep(a);
  drop(a);
  if (stale(argc, argv, "stale")) {
    // FULLREPORT: weavec: heap-use-after-free at {{.*}}typed-reuse.c:{{[0-9]+}}:{{[0-9]+}}: read of 4 bytes
    // STALE: weavec: note: built for speed
    printf("stale %d\n", peek());
    return 0;
  }
  struct node *b = make(2);
  if (b == NULL)
    return 1;
  // FAST: referenced: fresh
  // FULL: referenced: fresh
  printf("referenced: %s\n", same(b) ? "reused" : "fresh");
  const unsigned long was = address(b);
  drop(b);
  struct node *c = make(3);
  if (c == NULL)
    return 1;
  // FAST-NEXT: unreferenced: reused
  // FULL-NEXT: unreferenced: fresh
  printf("unreferenced: %s\n", address(c) == was ? "reused" : "fresh");
  drop(c);
  return 0;
}
