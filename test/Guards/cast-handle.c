// RFC 0054 amendment 34: what a handle leads to is checked where it is used.
// RUN: %weavec_cc -O2 -fweavec-safe -g %s -o %t
// RUN: %t 0 | FileCheck %s --check-prefix=OK
// RUN: not --crash %t 1 2>&1 | FileCheck %s --check-prefix=CHAR
// RUN: not --crash %t 2 2>&1 | FileCheck %s --check-prefix=FILL
// RUN: not --crash %t 3 2>&1 | FileCheck %s --check-prefix=BOOL
// RUN: not --crash %t 4 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: %weavec_cc -O0 -fweavec-safe -g %s -o %t0
// RUN: %t0 0 | FileCheck %s --check-prefix=OK
// RUN: not --crash %t0 1 2>&1 | FileCheck %s --check-prefix=CHAR
// RUN: not --crash %t0 2 2>&1 | FileCheck %s --check-prefix=FILL
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  const char *name;
};
struct flag {
  bool on;
};
struct holder {
  void *data;
  int count;
};

int main(int argc, char **argv) {
  const int which = argc > 1 ? atoi(argv[1]) : 0;
  struct node n = {NULL, "a node"};
  struct flag f = {false};
  void *handle = &n;
  void *flag = &f;
  struct holder h = {&n, 1};
  switch (which) {
  case 0: {
    const struct node *back = handle;
    const struct node *member = h.data;
    // OK: a node a node
    printf("%s %s\n", back->name, member->name);
    memset(handle, 0, sizeof n);
    break;
  }
  case 1: {
    // CHAR: bad-cast at {{.*}}cast-handle.c:[[#@LINE+1]]:{{[0-9]+}}: 0x{{[0-9a-f]+}} is not a 'char'
    char *bytes = handle;
    bytes[1] = 'A';
    break;
  }
  case 2:
    // FILL: bad-cast at {{.*}}: 0x{{[0-9a-f]+}} is in a 'struct node', whose pointers the 8 bytes written there would forge
    memset(handle, 'A', 8);
    break;
  case 3:
    // BOOL: bad-cast at {{.*}}: 0x{{[0-9a-f]+}} is in a 'struct flag', whose 'bool' members the 1 byte written there would forge
    memset(flag, 7, 1);
    break;
  default: {
    // MEMBER: bad-cast at {{.*}}cast-handle.c:[[#@LINE+1]]:{{[0-9]+}}: 0x{{[0-9a-f]+}} is not a 'long'
    long *number = h.data;
    *number = 1;
  }
  }
  return n.next != NULL || f.on;
}
