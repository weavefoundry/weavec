// RFC 0061: a function that takes one node out and releases it does not
// release what the struct owns: a caller that loses the rest is not told so,
// but which function does. One that releases all of it is said to.
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdlib.h>
#include <weavec.h>
struct n {
  struct n *WEAVEC_OWNED next;
  int k;
};
struct l {
  struct n *WEAVEC_OWNED head;
};
static void push(struct l *l, int k) {
  struct n *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->k = k;
  n->next = l->head;
  l->head = n;
}
static void removeOne(struct l *l, int k) {
  for (struct n *WEAVEC_OWNED *at = &l->head; *at; at = &(*at)->next)
    if ((*at)->k == k) {
      struct n *n = *at;
      *at = n->next;
      free(n);
      return;
    }
}
static void clear(struct l *l) {
  while (l->head) {
    struct n *n = l->head;
    l->head = n->next;
    free(n);
  }
}
int one(void) {
  struct l l = {0};
  push(&l, 1);
  removeOne(&l, 1);
  // CHECK: :[[#@LINE+3]]:3: error: returning while 'l.head' may still own its block
  // CHECK-NOT: WEAVEC_DROPS
  // CHECK: fix (likely): write 'clear(&l);' before the 'return'
  return 0;
}
int all(void) {
  struct l l = {0};
  push(&l, 1);
  clear(&l);
  return 0;
}
