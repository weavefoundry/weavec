// RFC 0043 amendment 104: an array of owners that one function empties and
// another releases.
//
// RUN: %weavec_cc -DACCEPT -fsyntax-only %s
// RUN: not %weavec_cc -fsyntax-only %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:
#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct item {
  char *WEAVEC_OWNED name;
  int n;
};
struct list {
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) items;
  int count;
};
static void clear(struct list *l) {
  for (int i = 0; i < l->count; i++) {
    free(l->items[i].name);
    l->items[i].name = NULL;
  }
}
void release(struct list *l) {
  clear(l);
  free(l->items);
  l->items = NULL;
  l->count = 0;
}

#ifndef ACCEPT
// Nothing emptied it.
void lost(struct list *l) {
  // CHECK: :[[#@LINE+1]]:8: error: the elements of 'l->items' may still own blocks when 'l->items' is released: 'l->items[i].name' [weavec-safe:owner-leak]
  free(l->items);
  l->items = NULL;
  l->count = 0;
}
// One object, which is not an array: its owner is named.
struct holder {
  struct item *WEAVEC_OWNED one;
};
static void rename_one(struct holder *h) { h->one->n = 0; }
void lost_one(struct holder *h) {
  rename_one(h);
  // CHECK: :[[#@LINE+1]]:8: error: 'h->one->name' may still own its block when 'h->one' is released [weavec-safe:owner-leak]
  free(h->one);
  h->one = NULL;
}
#endif
