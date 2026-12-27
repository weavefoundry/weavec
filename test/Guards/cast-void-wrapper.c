// RFC 0045: a function that returns `(void *)malloc(n)` says nothing of what
// the block holds: its callers do, each for its own (no `bad-cast`).
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t && %t | FileCheck %s
// CHECK: x fifteen
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct token {
  char *WEAVEC_OWNED text;
  int kind;
};

__attribute__((noinline)) static void *WEAVEC_OWNED get(size_t n) {
  void *p = (void *)malloc(n);
  if (p == NULL)
    abort();
  return p;
}

int main(void) {
  struct token *t = get(sizeof *t);
  t->kind = 1;
  t->text = get(8);
  strcpy(t->text, "fifteen");
  char *one = get(2);
  strcpy(one, "x");
  printf("%s %s\n", one, t->text);
  free(one);
  free(t->text);
  free(t);
  return 0;
}
