// RFC 0043 amendment 120: `old->prev->next = r;` takes `old` out of the place
// it is assigned to, and the program compares the two; the link of `r` that is
// assigned is compared with null.
// RUN: %weavec_cc -O2 -fweavec-safe -c -DREPLACE %s -o %t.o
// RUN: %weavec_cc -O2 -fweavec-safe %s %t.o -o %t
// RUN: %t | FileCheck %s
// RUN: not --crash %t place 2>&1 | FileCheck %s --check-prefix=PLACE
// RUN: not --crash %t link 2>&1 | FileCheck %s --check-prefix=LINK
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  struct node *prev;
  int value;
};
void replace(struct node *old, struct node *WEAVEC_OWNED r);

#ifdef REPLACE
void replace(struct node *old, struct node *WEAVEC_OWNED r) {
  // LINK: weavec: owner-leak at {{.*}}replaced-node.c:[[@LINE+1]]
  r->next = old->next;
  r->prev = old->prev;
  if (r->next)
    r->next->prev = r;
  // PLACE: weavec: owner-leak at {{.*}}replaced-node.c:[[@LINE+1]]
  old->prev->next = r;
  old->next = NULL;
  free(old);
}
#else
static struct node *WEAVEC_OWNED make(int value, struct node *WEAVEC_OWNED next) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->value = value;
  n->next = next;
  if (next)
    n->next->prev = n;
  return n;
}
int main(int argc, char **argv) {
  struct node *WEAVEC_OWNED list = make(1, make(2, make(3, NULL)));
  const char *mode = argc > 1 ? argv[1] : "";
  struct node *WEAVEC_OWNED r =
      make(9, strcmp(mode, "link") == 0 ? make(8, NULL) : NULL);
  // (The link back is wrong: the list's first node does not own the third.)
  if (strcmp(mode, "place") == 0) {
    list->next->next->prev = list;
    replace(list->next->next, r);
  } else {
    replace(list->next, r);
  }
  while (list) {
    struct node *next = list->next;
    printf("%d ", list->value); // CHECK: 1 9 3
    free(list);
    list = next;
  }
  puts("");
  return 0;
}
#endif
