// RFC 0056 (B2), amendments 29-31: a pointer a safe function makes from a
// member array, a row of an array or a member's address is one object of
// that member, in the function's own accesses and in the bound it passes to
// a safe callee (`held`), not the struct that holds it; a block of whole
// structs whose last member is one element and whose header holds a pointer
// is an array of them; a stepped pointer passed through a function pointer
// points to an element inside its bound (B3). Amendments 34 and 36: a
// correct `memset` through a pointer loaded from a member with no declared
// bound, and a safe function's result passed to a counted parameter, run.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.plain
// RUN: %t.fast | FileCheck %s --check-prefix=OK
// RUN: %t.full | FileCheck %s --check-prefix=OK
// RUN: %t.plain | FileCheck %s --check-prefix=OK
// RUN: not --crash %t.fast member 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t.full member 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t.plain member 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t.fast local 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t.fast scalar 2>&1 | FileCheck %s --check-prefix=SCALAR
// RUN: not --crash %t.full scalar 2>&1 | FileCheck %s --check-prefix=SCALAR
// RUN: not --crash %t.fast row 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t.fast same 2>&1 | FileCheck %s --check-prefix=SAME
// RUN: not --crash %t.full same 2>&1 | FileCheck %s --check-prefix=SAME
// RUN: not --crash %t.fast library 2>&1 | FileCheck %s --check-prefix=LIBRARY
// RUN: not --crash %t.fast trailing 2>&1 | FileCheck %s --check-prefix=TRAILING
// RUN: not --crash %t.full trailing 2>&1 | FileCheck %s --check-prefix=TRAILING
// RUN: not --crash %t.fast pointer 2>&1 | FileCheck %s --check-prefix=POINTER
// RUN: not --crash %t.full pointer 2>&1 | FileCheck %s --check-prefix=POINTER
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct pair { int a[4]; int b[4]; };
struct grid { int m[2][4]; int after; };
struct scalars { long x; long y; };
struct named { char name[8]; long count; };
struct item { const char *name; long data[1]; };
struct holder { char *WEAVEC_OWNED data; };

// MEMBER: weavec: pointer-out-of-bounds at {{.*}}found-bounds-members.c:[[@LINE+2]]:{{[0-9]+}}: read of 4 bytes at
// MEMBER: is 0 bytes after the 16-byte bounds of the pointer at
__attribute__((noinline)) int get(const int *p, int i) { return p[i]; }
// SCALAR: weavec: pointer-out-of-bounds at {{.*}}found-bounds-members.c:[[@LINE+2]]:{{[0-9]+}}: read of 8 bytes at
// SCALAR: is 0 bytes after the 8-byte bounds of the pointer at
__attribute__((noinline)) long next(const long *p) { return p[1]; }
// LIBRARY: weavec: pointer-out-of-bounds at {{.*}}found-bounds-members.c:[[@LINE+2]]:{{[0-9]+}}: write of 16 bytes at
// LIBRARY: is 0 bytes inside the 8-byte bounds of the pointer at
__attribute__((noinline)) void fill(char *p, size_t n) { memset(p, 'B', n); }
// TRAILING: weavec: pointer-out-of-bounds at {{.*}}found-bounds-members.c:[[@LINE+2]]:{{[0-9]+}}: write of 8 bytes at
// TRAILING: is 0 bytes after the 8-byte bounds of the pointer at
__attribute__((noinline)) void put(long *p, long i) { p[i] = 0x41414141; }
__attribute__((noinline)) int deref(const int *p) {
  // POINTER: weavec: pointer-out-of-bounds at {{.*}}found-bounds-members.c:[[@LINE+1]]:{{[0-9]+}}: read of 4 bytes at
  return *p;
}
__attribute__((noinline)) char *WEAVEC_OWNED make(size_t n, size_t *got) {
  char *WEAVEC_OWNED made = malloc(n);
  *got = made != NULL ? n : 0;
  return made;
}
__attribute__((noinline)) int take(char *WEAVEC_COUNTED_BY(n) WEAVEC_OWNED p,
                                   size_t n) {
  if (p == NULL)
    return 0;
  memset(p, 'C', n);
  const int last = p[n - 1];
  free(p);
  return last == 'C' ? 1 : 0;
}

static struct pair global;

int main(int argc, char **argv) {
  const char *which = argc > 1 ? argv[1] : "";
  struct pair *heap = calloc(1, sizeof *heap);
  struct grid *grid = calloc(1, sizeof *grid);
  struct scalars *scalars = calloc(1, sizeof *scalars);
  struct named *named = calloc(1, sizeof *named);
  struct item *items = calloc(2, sizeof *items);
  struct pair local = {{1, 2, 3, 4}, {5, 6, 7, 8}};
  int (*through)(const int *) = argc > 9 ? NULL : deref;
  int extra = argc > 9 ? 1 : 0;
  int total = 0;
  if (!heap || !grid || !scalars || !named || !items)
    abort();
  if (strcmp(which, "") == 0) {
    const int *p = local.a;
    total = get(heap->a, 3) + get(local.a, 3) + get(global.b, 3) + get(grid->m[1], 3) +
            p[3] + through(local.a + 3);
    fill(named->name, sizeof named->name);
    put(items[1].data, 0);
    struct holder holder;
    holder.data = malloc(16);
    if (holder.data == NULL)
      abort();
    memset(holder.data, 'x', 16);
    holder.data[15] = 0;
    size_t got = 0;
    char *WEAVEC_OWNED made = make(24, &got);
    total += (int)strlen(holder.data) - 15 + take(made, got) - 1;
    free(holder.data);
    // OK: total 12
    printf("total %d\n", total);
  } else if (strcmp(which, "member") == 0) {
    total = get(heap->a, 4 + extra);
  } else if (strcmp(which, "local") == 0) {
    total = get(local.a, 4 + extra);
  } else if (strcmp(which, "scalar") == 0) {
    total = (int)next(&scalars->x);
  } else if (strcmp(which, "row") == 0) {
    total = get(grid->m[0], 4 + extra);
  } else if (strcmp(which, "same") == 0) {
    const int *p = local.a;
    // SAME: weavec: pointer-out-of-bounds at {{.*}}found-bounds-members.c:[[@LINE+1]]:{{[0-9]+}}: read of 4 bytes at
    total = p[5 + extra];
  } else if (strcmp(which, "library") == 0) {
    fill(named->name, 16);
  } else if (strcmp(which, "trailing") == 0) {
    struct item *first = items;
    put(first->data, 1 + extra);
  } else if (strcmp(which, "pointer") == 0) {
    total = through(local.b + 4 + extra);
  }
  free(heap);
  free(grid);
  free(scalars);
  free(named);
  free(items);
  return total == 12 ? 0 : 1;
}
