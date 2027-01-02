// RFC 0056 §3, §5: a safe function that indexes a pointer with no declared
// bound compares the access with the bound the runtime's records give: a
// heap block (an array of the element's type, an array member, a trailing
// array, the data after a header, a block with no type), a global, a string
// literal, the program's arguments, a recorded local and a local of a
// guarded frame (a variable-length array too), in both directions; a header
// that holds no pointer is part of its trailing array's run; memory with no
// record is one object;
// a released block has no bytes. The report says where the bound came from
// (*Diagnostics*: the three forms).
// RUN: %weavec_cc -O2 %s -o %t.fast
// RUN: %weavec_cc -O2 -fweavec-safe-checks=full %s -o %t.full
// RUN: %weavec_cc -O0 %s -o %t.plain
// RUN: %t.fast ok | FileCheck %s --check-prefix=OK
// RUN: %t.full ok | FileCheck %s --check-prefix=OK
// RUN: %t.plain ok | FileCheck %s --check-prefix=OK
// RUN: not --crash %t.fast heap 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t.full heap 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t.plain heap 2>&1 | FileCheck %s --check-prefix=HEAP
// RUN: not --crash %t.fast below 2>&1 | FileCheck %s --check-prefix=BELOW
// RUN: not --crash %t.fast member 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t.fast trailing 2>&1 | FileCheck %s --check-prefix=TRAILING
// RUN: not --crash %t.fast header 2>&1 | FileCheck %s --check-prefix=HEADER
// RUN: not --crash %t.fast untyped 2>&1 | FileCheck %s --check-prefix=UNTYPED
// RUN: not --crash %t.fast global 2>&1 | FileCheck %s --check-prefix=GLOBAL
// RUN: not --crash %t.fast literal 2>&1 | FileCheck %s --check-prefix=LITERAL
// RUN: not --crash %t.fast argument 2>&1 | FileCheck %s --check-prefix=ARGUMENT
// RUN: not --crash %t.fast recorded 2>&1 | FileCheck %s --check-prefix=RECORDED
// RUN: not --crash %t.fast frame 2>&1 | FileCheck %s --check-prefix=FRAME
// RUN: not --crash %t.full frame 2>&1 | FileCheck %s --check-prefix=FRAME
// RUN: not --crash %t.fast dynamic 2>&1 | FileCheck %s --check-prefix=DYNAMIC
// RUN: not --crash %t.full dynamic 2>&1 | FileCheck %s --check-prefix=DYNAMIC
// RUN: not --crash %t.fast end 2>&1 | FileCheck %s --check-prefix=END
// RUN: not --crash %t.fast norecord 2>&1 | FileCheck %s --check-prefix=NORECORD
// RUN: not --crash %t.fast released 2>&1 | FileCheck %s --check-prefix=RELEASED
// RUN: not --crash %t.full released 2>&1 | FileCheck %s --check-prefix=RELEASED
#define _GNU_SOURCE 1 // RTLD_DEFAULT
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <weavec.h>

struct message { char name[8]; void (*done)(void); };
struct packet { long length; long words[]; };
struct header { const char *owner; long count; };
struct range { int *begin; int *end; };

static int table[16];
static int *kept;

// HEAP: weavec: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE+9]]:{{[0-9]+}}: read of 4 bytes at 0x{{[0-9a-f]+}}
// HEAP-NEXT: #0 {{.*}} in element
// HEAP: weavec: 0x{{[0-9a-f]+}} is 0 bytes after the 12-byte bounds of the pointer at 0x{{[0-9a-f]+}}
// HEAP-NEXT: weavec: the bounds were found: 0x{{[0-9a-f]+}} is 0 bytes inside the 12-byte heap object of type 'int' at 0x{{[0-9a-f]+}}
// HEAP: weavec: summary: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE+5]]:{{[0-9]+}} in element
// BELOW: weavec: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE+4]]:{{[0-9]+}}: read of 4 bytes at 0x{{[0-9a-f]+}}
// BELOW: is 4 bytes before the 12-byte bounds of the pointer at
// GLOBAL: weavec: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE+2]]:{{[0-9]+}}: read of 4 bytes at
// GLOBAL: weavec: the bounds were found: 0x{{[0-9a-f]+}} is 0 bytes inside the 64-byte global 'table' defined at {{.*}}found-bounds.c
WEAVEC_SAFE __attribute__((noinline)) int element(const int *p, long i) { return p[i]; }

// MEMBER: weavec: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE+7]]:{{[0-9]+}}: read of 1 bytes at
// MEMBER: is 0 bytes after the 8-byte bounds of the pointer at
// MEMBER-NEXT: weavec: the bounds were found: 0x{{[0-9a-f]+}} is 0 bytes inside the 16-byte heap object of type 'struct message' at
// LITERAL: weavec: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE+4]]:{{[0-9]+}}: read of 1 bytes at
// LITERAL: weavec: the bounds were found: 0x{{[0-9a-f]+}} is 0 bytes inside the 3-byte object at 0x{{[0-9a-f]+}} (a constant of the program, or one of its arguments or its environment)
// ARGUMENT: weavec: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE+2]]:{{[0-9]+}}: read of 1 bytes at
// ARGUMENT: weavec: the bounds were found: 0x{{[0-9a-f]+}} is 0 bytes inside the 9-byte object at 0x{{[0-9a-f]+}} (a constant of the program, or one of its arguments or its environment)
WEAVEC_SAFE __attribute__((noinline)) char byte(const char *p, long i) { return p[i]; }

// TRAILING: weavec: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE+6]]:{{[0-9]+}}: read of 8 bytes at
// TRAILING: is 0 bytes after the 32-byte bounds of the pointer at
// TRAILING-NEXT: weavec: the bounds were found: 0x{{[0-9a-f]+}} is 0 bytes inside the 32-byte heap object of type 'struct packet' at
// HEADER: weavec: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE+3]]:{{[0-9]+}}: read of 8 bytes at
// HEADER: is 0 bytes after the 32-byte bounds of the pointer at
// HEADER-NEXT: weavec: the bounds were found: 0x{{[0-9a-f]+}} is 16 bytes inside the 48-byte heap object of type 'struct header' at
WEAVEC_SAFE __attribute__((noinline)) long word(const long *p, long i) { return p[i]; }

// UNTYPED: weavec: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE+2]]:{{[0-9]+}}: read of 8 bytes at
// UNTYPED: is 0 bytes after the 40-byte bounds of the pointer at
WEAVEC_SAFE __attribute__((noinline)) double number(const double *p, long i) { return p[i]; }

// END: weavec: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE+4]]:{{[0-9]+}}: read of 4 bytes at
// END: is 4 bytes before the 12-byte bounds of the pointer at
// END-NEXT: weavec: the bounds were found: 0x{{[0-9a-f]+}} is 0 bytes inside the 12-byte heap object of type 'int' at
// (An end pointer's run is the one that ends there.)
WEAVEC_SAFE __attribute__((noinline)) int last(const struct range *r, long back) { return r->end[-back]; }

// A block whose type the compiler does not see.
WEAVEC_GUARDED __attribute__((noinline)) void *block(size_t bytes) {
  size_t volatile size = bytes;
  return malloc(size);
}

// RECORDED: weavec: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE-26]]:{{[0-9]+}}: read of 1 bytes at
// RECORDED: is 0 bytes after the 24-byte bounds of the pointer at
// (A guarded function is between the local and the question: the caller
// holds the bound, and guarded code does not pass it on.)
WEAVEC_GUARDED __attribute__((noinline)) char through(const char *p, long i) { return byte(p, i); }
WEAVEC_SAFE __attribute__((noinline)) char recorded(long i) {
  char local[24];
  memset(local, 'r', sizeof local);
  return through(local, i);
}

// FRAME: weavec: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE-37]]:{{[0-9]+}}: read of 1 bytes at
// FRAME: is 0 bytes after the 20-byte bounds of the pointer at
// FRAME-NEXT: weavec: the bounds were found: 0x{{[0-9a-f]+}} is 0 bytes inside 'local' (20 bytes at offset {{[0-9]+}}) in the frame of frame
WEAVEC_GUARDED __attribute__((noinline)) char frame(long i) {
  char local[20];
  memset(local, 'f', sizeof local);
  return byte(local, i);
}

// DYNAMIC: weavec: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE-46]]:{{[0-9]+}}: read of 1 bytes at
// DYNAMIC: is 0 bytes after the 13-byte bounds of the pointer at
WEAVEC_GUARDED __attribute__((noinline)) char dynamic(long n, long i) {
  char local[n];
  memset(local, 'd', (size_t)n);
  return byte(local, i);
}

// NORECORD: weavec: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE-63]]:{{[0-9]+}}: read of 4 bytes at
// NORECORD-NEXT: #0 {{.*}} in element
// NORECORD: is 0 bytes after the 4-byte bounds of the pointer at
// NORECORD-NEXT: weavec: the pointer has no declared bound and 0x{{[0-9a-f]+}} has no record (memory WeaveC did not allocate or define): one object, or one string; declare the bound of 'p'

// RELEASED: weavec: pointer-out-of-bounds at {{.*}}found-bounds.c:[[@LINE+5]]:{{[0-9]+}}: read of 4 bytes at
// RELEASED: bounds of the pointer at
// RELEASED-NEXT: weavec: the bounds were found: the block was released
// RELEASED-NEXT: weavec: 0x{{[0-9a-f]+}} is 0 bytes inside the 12-byte heap block of type 'int' at 0x{{[0-9a-f]+}}; it was released
WEAVEC_GUARDED __attribute__((noinline)) int *stale(void) { return kept; }
WEAVEC_SAFE __attribute__((noinline)) int released(void) { return stale()[1]; }

WEAVEC_GUARDED int main(int argc, char **argv) {
  const char *which = argc > 1 ? argv[1] : "";
  int *three = calloc(3, sizeof *three);
  struct message *m = calloc(1, sizeof *m);
  struct packet *p = malloc(sizeof *p + 3 * sizeof(long));
  struct header *h = calloc(1, sizeof *h + 4 * sizeof(long));
  double *numbers = block(5 * sizeof(double));
  struct range r = {three, three + 3};
  // (The library's own `mmap`, which keeps no record of what it maps.)
  void *(*map)(void *, size_t, int, int, int, off_t) =
      (void *(*)(void *, size_t, int, int, int, off_t))dlsym(RTLD_DEFAULT, "mmap");
  int *page = map(NULL, 16384, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  if (!three || !m || !p || !h || !numbers || page == MAP_FAILED)
    return 2;
  memset(p, 0, sizeof *p + 3 * sizeof(long));
  memset(numbers, 0, 5 * sizeof(double));
  if (strcmp(which, "ok") == 0) {
    long total = element(three, 2) + element(three + 2, -2) + byte(m->name, 7) + word(p->words, 2) +
                 word((const long *)(h + 1), 3) + (long)number(numbers, 4) + element(table, 15) +
                 byte("hi", 2) + byte(argv[1], 2) + recorded(23) + frame(19) + last(&r, 1) + last(&r, 3) +
                 element(page, 0) + dynamic(13, 12) + dynamic(13, 0) + word(p->words, -1);
    // OK: found 416
    printf("found %ld\n", total);
    return 0;
  }
  if (strcmp(which, "heap") == 0)
    return element(three, 3);
  if (strcmp(which, "below") == 0)
    return element(three, -1);
  if (strcmp(which, "member") == 0)
    return byte(m->name, 8);
  if (strcmp(which, "trailing") == 0)
    return (int)word(p->words, 3);
  if (strcmp(which, "header") == 0)
    return (int)word((const long *)(h + 1), 4);
  if (strcmp(which, "untyped") == 0)
    return (int)number(numbers, 5);
  if (strcmp(which, "global") == 0)
    return element(table, 16);
  if (strcmp(which, "literal") == 0)
    return byte("hi", 3);
  if (strcmp(which, "argument") == 0)
    return byte(argv[1], 9);
  if (strcmp(which, "recorded") == 0)
    return recorded(24);
  if (strcmp(which, "frame") == 0)
    return frame(20);
  if (strcmp(which, "dynamic") == 0)
    return dynamic(13, 13);
  if (strcmp(which, "end") == 0)
    return last(&r, 4);
  if (strcmp(which, "norecord") == 0)
    return element(page, 1);
  if (strcmp(which, "released") == 0) {
    kept = three;
    free(three);
    return released();
  }
  return 1;
}
