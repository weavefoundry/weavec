// RFC 0054 amendment 29: the process's arguments and environment are text. A
// struct with a pointer in it was never made there, so container_of from one of
// their characters stops; the characters and the arrays are read as ever.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.o0
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.o0 x12345678 | FileCheck %s
// RUN: %t.fast x12345678 | FileCheck %s
// RUN: %t.full x12345678 | FileCheck %s
// RUN: not --crash %t.o0 xAAAAAAAABBBBBBBB whole 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: not --crash %t.fast xAAAAAAAABBBBBBBB whole 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: not --crash %t.full xAAAAAAAABBBBBBBB whole 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: not --crash env V=xAAAAAAAABBBBBBBB %t.fast 0 environment 2>&1 | FileCheck %s --check-prefix=WHOLE
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct pair {
  char mark;
  int *next;
};
static struct pair *whole(char *mark) {
  return (struct pair *)(mark - offsetof(struct pair, mark));
}
struct four {
  char bytes[4];
};
int main(int argc, char **argv) {
  if (argc < 2)
    return 0;
  if (argc > 2) {
    char *text = strcmp(argv[2], "whole") == 0 ? argv[1] : getenv("V");
    if (!text)
      return 0;
    // WHOLE: weavec: bad-cast at {{.*}}cast-arguments.c:25:31: 0x{{[0-9a-f]+}} is not a 'struct pair'
    struct pair *p = whole(text);
    printf("%d\n", *p->next);
    return 0;
  }
  const void *raw = argv[1];
  const struct four *four = raw;
  // CHECK: x123
  printf("%.4s\n", four->bytes);
  // CHECK: 2 x12345678
  char **list = argv;
  printf("%d %s\n", argc, list[1]);
  return 0;
}
