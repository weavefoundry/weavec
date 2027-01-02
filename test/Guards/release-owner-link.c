// RFC 0043 amendment 117: `free(n)`, where the function was given `n` and
// knows nothing of its link: the program stops with `owner-leak` when the link
// still owns a block, in both builds.
// RUN: %weavec_cc -O2 -fweavec-safe -DOTHER -c %s -o %t.o
// RUN: %weavec_cc -O2 -fweavec-safe %s %t.o -o %t.fast
// RUN: %weavec_cc -O0 -fweavec-safe %s %t.o -o %t.full
// RUN: %t.fast | FileCheck %s --check-prefix=OK
// RUN: %t.full | FileCheck %s --check-prefix=OK
// RUN: not --crash %t.fast chain 2>&1 | FileCheck %s --check-prefix=CHAIN
// RUN: not --crash %t.full chain 2>&1 | FileCheck %s --check-prefix=CHAIN
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct tree {
  int value;
  struct tree *WEAVEC_OWNED left, *WEAVEC_OWNED right;
};
void tree_free(struct tree *WEAVEC_OWNED t);

#ifdef OTHER
void tree_free(struct tree *WEAVEC_OWNED t) {
  if (t != NULL)
    printf("free %d\n", t->value);
  // CHAIN: weavec: owner-leak at {{.*}}release-owner-link.c:[[@LINE+1]]:{{[0-9]+}}: 't' is released while 't->right' owns a block
  free(t);
}
#else

static struct tree *WEAVEC_OWNED make(int value,
                                      struct tree *WEAVEC_OWNED right) {
  struct tree *t = calloc(1, sizeof *t);
  if (!t)
    abort();
  t->value = value;
  t->right = right;
  return t;
}

int main(int argc, char **argv) {
  (void)argv;
  // (Nothing is there.)
  tree_free(NULL);
  tree_free(make(argc, NULL));
  // OK: free 1
  // OK-NEXT: done
  if (argc > 1) {
    struct tree *t = make(1, make(2, NULL));
    tree_free(t);
  }
  puts("done");
  return 0;
}
#endif
