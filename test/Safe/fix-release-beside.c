// RFC 0061 amendment 54: a block that a pointer to a function in a struct made
// is released by the one beside it that takes a block.
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe %s 2>&1 | FileCheck %s
#include <stddef.h>
#include <weavec.h>
struct suite {
  void *context;
  void *WEAVEC_OWNED (*get)(void *context, size_t n);
  void (*log)(const char *text);
  void (*put)(void *context, void *WEAVEC_OWNED p);
};
struct node {
  int v;
};
struct node *WEAVEC_OWNED make(const struct suite *mem, int v) {
  struct node *n = mem->get(mem->context, sizeof *n);
  if (n == NULL)
    return NULL;
  if (v < 0)
    // CHECK: returning while 'n' may still own its block
    // CHECK: write 'mem->put(mem->context, n);' before the 'return'
    return NULL;
  n->v = v;
  return n;
}
// (There is no telling which of two releases it.)
struct pools {
  void *WEAVEC_OWNED (*get)(size_t n);
  void (*put)(void *WEAVEC_OWNED p);
  void (*lose)(void *WEAVEC_OWNED p);
};
struct node *WEAVEC_OWNED make_either(const struct pools *mem, int v) {
  struct node *n = mem->get(sizeof *n);
  if (n == NULL)
    return NULL;
  if (v < 0)
    // CHECK: returning while 'n' may still own its block
    // CHECK-NOT: write '
    return NULL;
  n->v = v;
  return n;
}
