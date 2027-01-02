// RFC 0056 amendment 61: the text after a header goes to the end of the block,
// of whatever length.

// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t
// RUN: %t 6 | FileCheck %s
// RUN: %t 11 | FileCheck %s
// RUN: not --crash %t 5 2>&1 | FileCheck --check-prefix=SHORT %s
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe %s -o %t.full
// RUN: %t.full 6 | FileCheck %s
// RUN: not --crash %t.full 5 2>&1 | FileCheck --check-prefix=SHORT %s

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct header {
  long length;
};

__attribute__((noinline)) static struct header *WEAVEC_OWNED make(size_t room) {
  struct header *h = calloc(1, sizeof *h + room);
  if (h == NULL)
    exit(1);
  h->length = (long)room;
  return h;
}

int main(int argc, char **argv) {
  struct header *h = make(argc > 1 ? strtoul(argv[1], NULL, 10) : 0);
  char *text = (char *)(h + 1);
  // SHORT: weavec: {{.*}} at {{.*}}found-bounds-header.c:[[@LINE+1]]
  strcpy(text, "hello");
  // CHECK: hello
  puts(text);
  free(h);
  return 0;
}
