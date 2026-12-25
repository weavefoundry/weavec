// RFC 0061: the last element of an array takes another's place, and the count
// says that it went: the store of null after `a[0] = a[--n];` is certain.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/heap.c
// RUN: cd %t && %weavec fix heap.c -- | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/heap.c
// RUN: cd %t && %weavec check heap.c -- | FileCheck %s --check-prefix=CLEAN
// FIX: 0 after
// CLEAN: no errors
#include <stdlib.h>

struct item {
  int key;
};
struct heap {
  // FIXED: struct item *WEAVEC_OWNED a[16];
  struct item *a[16];
  int n;
};

// FIXED: static struct item *WEAVEC_OWNED pop(struct heap *h) {
static struct item *pop(struct heap *h) {
  if (h->n == 0)
    return NULL;
  struct item *top = h->a[0];
  // FIXED: h->a[0] = h->a[--h->n];
  // FIXED-NEXT: h->a[h->n] = NULL;
  h->a[0] = h->a[--h->n];
  for (int i = 0; i + 1 < h->n; i++)
    if (h->a[i]->key > h->a[i + 1]->key) {
      struct item *t = h->a[i];
      h->a[i] = h->a[i + 1];
      h->a[i + 1] = t;
    }
  return top;
}

void clear(struct heap *h) {
  struct item *it;
  while ((it = pop(h)) != NULL)
    free(it);
}
