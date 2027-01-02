// RFC 0061 amendment 7: the root of a priority queue goes out and the last
// element takes its place. With one element left both are the same, so null is
// stored in the last place after it was moved, not where it is read.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/heap.c
// RUN: cd %t && %weavec fix heap.c -- | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/heap.c
// RUN: cd %t && %weavec_cc -O2 -fweavec-safe heap.c -o heap && ./heap
// FIX: 0 after
#include <stdlib.h>

struct node {
  int vertex, dist;
};
struct heap {
  int size;
  int pos[8];
  struct node *array[8];
};

static struct node *extract(struct heap *h) {
  if (h->size == 0)
    return NULL;
  // FIXED: struct node *root = h->array[0];
  // FIXED-NEXT: struct node *last = h->array[h->size - 1];
  // FIXED-NEXT: h->array[0] = last;
  // FIXED-NEXT: h->array[h->size - 1] = NULL;
  struct node *root = h->array[0];
  struct node *last = h->array[h->size - 1];
  h->array[0] = last;
  h->pos[root->vertex] = h->size - 1;
  h->pos[last->vertex] = 0;
  --h->size;
  return root;
}

int main(void) {
  struct heap h = {0};
  for (int i = 0; i < 3; i++) {
    struct node *n = malloc(sizeof *n);
    if (!n)
      return 1;
    n->vertex = i;
    n->dist = i;
    h.array[h.size++] = n;
  }
  int sum = 0;
  for (struct node *n; (n = extract(&h)) != NULL;) {
    sum = sum * 4 + n->vertex + 1;
    free(n);
  }
  return sum == 1 * 16 + 3 * 4 + 2 ? 0 : 2;
}
