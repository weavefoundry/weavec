// RFC 0043, amendments 108 and 332: a list whose first node is stored where
// its count is 0, and which a function of another file may reset: what the
// head holds then is compared with null when the program runs.
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -DRESET -c %s -o %t.o
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O0 -g %s %t.o -o %t0
// RUN: %t0 | FileCheck %s
// RUN: not --crash %t0 kept 2>&1 | FileCheck %s --check-prefix=KEPT
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O2 -g %s %t.o -o %t2
// RUN: %t2 | FileCheck %s
// RUN: not --crash %t2 kept 2>&1 | FileCheck %s --check-prefix=KEPT
// CHECK: {{^}}0 0{{$}}
// KEPT: weavec: owner-leak at {{.*}}: 'l.head' is assigned over while it owns a block
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct node {
  struct node *WEAVEC_OWNED next;
  double value;
};
struct list {
  struct node *WEAVEC_OWNED head;
  struct node *tail;
  int count;
};
#ifdef RESET
int mode;
void list_reset(struct list *l) {
  l->count = 0;
  l->tail = NULL;
  if (mode) {
    while (l->head) {
      struct node *n = l->head;
      l->head = n->next;
      free(n);
    }
  }
}
#else
extern int mode;
extern void list_reset(struct list *l);
struct list emptied(const double *v, size_t count) {
  struct list l = {0};
  for (size_t i = 0; i < count; i++) {
    struct node *n = calloc(1, sizeof *n);
    if (!n)
      break;
    n->value = v[i];
    if (!l.count)
      l.head = n;
    else
      l.tail->next = n;
    l.tail = n;
    l.count++;
    list_reset(&l);
  }
  return l;
}
int main(int argc, char **argv) {
  (void)argv;
  mode = argc < 2;
  struct list l = emptied((double[]){1, 2, 3}, 3);
  printf("%d %d\n", l.head != NULL, l.count);
  while (l.head) {
    struct node *n = l.head;
    l.head = n->next;
    free(n);
  }
}
#endif
