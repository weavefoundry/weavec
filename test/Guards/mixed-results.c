// RFC 0043 amendment 216: a function that returns what its parameter owns on one
// path and a reference on another says nothing of it to its callers, so what it
// returns is marked (RFC 0058): the block is not reused while a caller has it,
// and reads as zeros once it is released.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fno-inline -fweavec-safe %s -o %t.calls
// RUN: %t.calls | FileCheck %s
// CHECK: 0
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct text {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(length) at;
  size_t length;
};

static void text_fill(struct text *t, char c) {
  char *WEAVEC_OWNED p = calloc(16, 1);
  if (p == NULL)
    abort();
  memset(p, c, 15);
  free(t->at);
  t->length = 16;
  t->at = p;
}

static void text_drop(struct text *WEAVEC_DROPS t) {
  free(t->at);
  t->at = NULL;
  t->length = 0;
}

static const char *other;
static const char *either(struct text *t, int own) {
  return own ? t->at : other;
}

static char read_late(int own) {
  struct text t = {0};
  text_fill(&t, 'a');
  const char *s = either(&t, own);
  text_drop(&t);
  // (A block of the same type, which would be the one that was released.)
  struct text u = {0};
  text_fill(&u, 'S');
  char c = s[0];
  text_drop(&u);
  return c;
}

int main(int argc, char **argv) {
  (void)argv;
  printf("%d\n", read_late(argc));
  return 0;
}
