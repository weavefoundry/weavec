// RFC 0056 amendment 46: a library call's `void *` with no declared size has
// its bound found as a pointer to a type has: bytes that are read run to the
// object's end, bytes that are written stop before a pointer of the object,
// which they would forge.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.0
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.2
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.0 | FileCheck %s
// RUN: %t.2 | FileCheck %s
// RUN: %t.full | FileCheck %s
// RUN: not --crash %t.2 1 2>&1 | FileCheck %s --check-prefix=STOP1
// RUN: not --crash %t.full 1 2>&1 | FileCheck %s --check-prefix=STOP1
// RUN: not --crash %t.2 2 2>&1 | FileCheck %s --check-prefix=STOP2
// RUN: not --crash %t.full 2 2>&1 | FileCheck %s --check-prefix=STOP2
// RUN: not --crash %t.2 3 2>&1 | FileCheck %s --check-prefix=STOP3
// RUN: not --crash %t.full 3 2>&1 | FileCheck %s --check-prefix=STOP3
// RUN: not --crash %t.2 4 2>&1 | FileCheck %s --check-prefix=STOP4
// RUN: not --crash %t.full 4 2>&1 | FileCheck %s --check-prefix=STOP4
// RUN: not --crash %t.2 5 2>&1 | FileCheck %s --check-prefix=STOP5
// RUN: not --crash %t.full 5 2>&1 | FileCheck %s --check-prefix=STOP5
// RUN: not --crash %t.2 6 2>&1 | FileCheck %s --check-prefix=STOP6
// RUN: not --crash %t.full 6 2>&1 | FileCheck %s --check-prefix=STOP6
// RUN: not --crash %t.2 7 2>&1 | FileCheck %s --check-prefix=STOP7
// RUN: not --crash %t.full 7 2>&1 | FileCheck %s --check-prefix=STOP7
// RUN: not --crash %t.2 8 2>&1 | FileCheck %s --check-prefix=STOP8
// RUN: not --crash %t.full 8 2>&1 | FileCheck %s --check-prefix=STOP8
// RUN: not --crash %t.2 9 2>&1 | FileCheck %s --check-prefix=STOP9
// RUN: not --crash %t.full 9 2>&1 | FileCheck %s --check-prefix=STOP9
// RUN: not --crash %t.2 10 2>&1 | FileCheck %s --check-prefix=STOP10
// RUN: not --crash %t.full 10 2>&1 | FileCheck %s --check-prefix=STOP10
// RUN: not --crash %t.2 11 2>&1 | FileCheck %s --check-prefix=STOP11
// RUN: not --crash %t.full 11 2>&1 | FileCheck %s --check-prefix=STOP11
// CHECK: 1234
// CHECK-NEXT: 0 28 0 3
// STOP1: weavec: {{.*}}-overflow at {{.*}}write of 6 bytes
// STOP2: weavec: pointer-out-of-bounds at {{.*}}write of 9 bytes
// STOP3: weavec: pointer-out-of-bounds at {{.*}}write of 9 bytes
// STOP4: weavec: bad-cast at {{.*}} is in a 'struct record', whose pointers the 1 byte written there would forge
// STOP5: weavec: pointer-out-of-bounds at {{.*}}write of 97 bytes
// STOP6: weavec: pointer-out-of-bounds at {{.*}}read of 97 bytes
// STOP7: weavec: pointer-out-of-bounds at {{.*}}write of 9 bytes
// STOP8: weavec: pointer-out-of-bounds at {{.*}}write of 11 bytes
// STOP9: weavec: unterminated-string at
// STOP10: weavec: pointer-out-of-bounds at {{.*}}read of 5 bytes
// STOP11: weavec: pointer-out-of-bounds at {{.*}}write of 8 bytes
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <weavec.h>

#define APART __attribute__((noinline)) static

struct record {
  long n;
  char text[8];
  char *q;
  bool on;
  int tail[4];
};
struct flexible {
  char *q;
  size_t n;
  char data[];
};
struct mapping {
  void *bytes;
};

APART void *WEAVEC_OWNED allocate(size_t n) {
  void *p = malloc(n);
  if (p == NULL)
    exit(1);
  return p;
}
APART void *same(void *p WEAVEC_LIFETIMEBOUND) { return p; }

APART void copy(const char *s, size_t n) {
  char *c = strcpy(allocate(n), s);
  puts(c);
  free(c);
}
APART void put(void *to, size_t n) { memset(same(to), 7, n); }
APART void zero(void *to, size_t n) { memset(to, 0, n); }
APART unsigned long sum(const void *from, size_t n) {
  unsigned char bytes[128];
  unsigned long total = 0;
  memcpy(bytes, from, n);
  for (size_t i = 0; i < n; ++i)
    total += bytes[i];
  return total;
}
APART int last(const struct mapping *m, size_t n) {
  unsigned char bytes[4096];
  memcpy(bytes, m->bytes, n);
  return bytes[n - 1];
}
APART size_t length(const void *s) { return strlen(s); }

WEAVEC_GUARDED int main(int argc, char **argv) {
  static struct record global;
  struct record *r = calloc(2, sizeof *r);
  struct flexible *f = calloc(1, sizeof *f + 10);
  struct mapping m;
  char u[4];
  m.bytes = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE,
                 -1, 0);
  memset(u, 'u', sizeof u);
  switch (argc > 1 ? atoi(argv[1]) : 0) {
  case 0: // As many bytes as there are.
    copy("1234", 5);
    put(r, 16);
    put(r[1].text, 8);
    put(r->tail, 16);
    put(global.text, 8);
    put(f->data, 10);
    put(u, 4);
    zero(r, 2 * sizeof *r);
    zero(&global, sizeof global);
    zero(f, sizeof *f + 10);
    printf("%lu %lu %d %zu\n", sum(r, 2 * sizeof *r), sum(u, 4),
           last(&m, 4096), length("abc"));
    break;
  case 1:
    copy("12345", 5);
    break;
  case 2: // Into the pointer after the member.
    put(r->text, 9);
    break;
  case 3:
    put(r[1].text, 9);
    break;
  case 4: // The pointer itself.
    put(&r->q, 1);
    break;
  case 5:
    zero(r, 2 * sizeof *r + 1);
    break;
  case 6:
    sum(r, 2 * sizeof *r + 1);
    break;
  case 7:
    put(global.text, 9);
    break;
  case 8:
    put(f->data, 11);
    break;
  case 9:
    length(u);
    break;
  case 10:
    m.bytes = u;
    last(&m, 5);
    break;
  case 11: {
    long *gone = malloc(sizeof *gone);
    free(gone);
    put(gone, sizeof *gone);
    break;
  }
  }
  free(r);
  free(f);
}
