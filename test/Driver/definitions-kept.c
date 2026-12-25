// RFC 0043 amendment 100: two files that do not agree on whether a function
// keeps the block it takes are a definition-mismatch, in the link and in
// `weavec check`. The order of the two annotations says nothing.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && not %weavec check append.c other.c 2>&1 | FileCheck %s
// RUN: cd %t && not %weavec_cc -fweavec-safe append.c other.c -o %t/out 2>&1 | FileCheck %s
// RUN: cd %t && %weavec check append.c user.c | FileCheck %s --check-prefix=SAME
// CHECK: 'append' {{.*}}definition-mismatch
// SAME: weavec: no errors
//--- node.h
#include <stdlib.h>
#include <weavec.h>
struct node {
  int value;
  struct node *WEAVEC_OWNED next;
};
struct node *WEAVEC_OWNED node_new(void);
void node_free(struct node *WEAVEC_OWNED n);
//--- append.c
#include "node.h"
struct node *WEAVEC_OWNED node_new(void) { return calloc(1, sizeof(struct node)); }
void node_free(struct node *WEAVEC_OWNED n) {
  while (n) {
    struct node *next = n->next;
    n->next = NULL;
    free(n);
    n = next;
  }
}
void append(struct node *to, struct node *WEAVEC_OWNED WEAVEC_ESCAPES n) {
  n->next = to->next;
  to->next = n;
}
//--- user.c
#include "node.h"
void append(struct node *to, struct node *WEAVEC_ESCAPES WEAVEC_OWNED n);
int main(void) {
  struct node *root = node_new();
  struct node *n = node_new();
  if (root && n) {
    append(root, n);
    n->value = 1;
  } else {
    node_free(n);
  }
  node_free(root);
  return 0;
}
//--- other.c
#include "node.h"
void append(struct node *to, struct node *WEAVEC_OWNED n);
int main(void) {
  struct node *root = node_new();
  struct node *n = node_new();
  if (root && n)
    append(root, n);
  else
    node_free(n);
  node_free(root);
  return 0;
}
