// RFC 0043 amendment 282: `ext(b, &b)`, of a function in another file: the block
// is read first, and the place is null when the function runs.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec_cc -O2 -fweavec-safe main.c other.c -o x && ./x | FileCheck %s
// RUN: cd %t && %weavec_cc -O0 -fweavec-safe main.c other.c -o y && ./y | FileCheck %s
// RUN: cd %t && %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full main.c other.c -o z && ./z | FileCheck %s
// CHECK: put: nothing was there
// CHECK-NEXT: put: 1 was there
// CHECK-NEXT: 2
// CHECK-NEXT: put: nothing was there
// CHECK-NEXT: 3
//--- node.h
#include <weavec.h>
struct node {
  int v;
  struct node *WEAVEC_OWNED next;
};
void put(struct node *WEAVEC_OWNED n, struct node *WEAVEC_OWNED *to);
void drop(struct node *WEAVEC_OWNED n);
//--- other.c
#include "node.h"
#include <stdio.h>
#include <stdlib.h>
void drop(struct node *WEAVEC_OWNED n) {
  if (!n)
    return;
  drop(n->next);
  free(n);
}
void put(struct node *WEAVEC_OWNED n, struct node *WEAVEC_OWNED *to) {
  if (*to)
    printf("put: %d was there\n", (*to)->v);
  else
    printf("put: nothing was there\n");
  drop(*to);
  *to = n;
}
//--- main.c
#include "node.h"
#include <stdio.h>
#include <stdlib.h>
static struct node *WEAVEC_OWNED make(int v) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->v = v;
  return n;
}
int main(void) {
  struct node *b = make(1);
  put(b, &b);
  put(make(2), &b);
  printf("%d\n", b->v);
  b->next = make(3);
  put(b->next, &b->next);
  printf("%d\n", b->next->v);
  drop(b);
}
