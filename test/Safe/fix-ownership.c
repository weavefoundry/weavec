// RFC 0043 amendment 19, RFC 0049: owner-slot's fix is certain: an element
// given up is assigned in the next statement.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/bag.c
// RUN: %weavec fix %t/bag.c -- | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/bag.c
// RUN: %weavec_cc -fsyntax-only -fweavec-safe %t/bag.c
#include <stdlib.h>
#include <weavec.h>

struct item { char *WEAVEC_OWNED name; int v; };
struct bag {
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at;
  size_t n;
};
// FIX: 4 edits in 1 file; 2 errors before, 0 after

void clear(struct bag *b, size_t i) {
  // FIXED: {{^}}  free(b->at[i].name);
  // FIXED-NEXT: {{^}}  b->at[i].name = NULL;
  free(b->at[i].name);
  b->at[i].v = 0;
}
void clear_all(struct bag *b) {
  for (size_t i = 0; i < b->n; i++)
    // FIXED: { free(b->at[i].name); b->at[i].name = NULL; }
    free(b->at[i].name);
}
// (Amendment 136: the compiler clears what the count leaves out.)
struct item last(struct bag *b) {
  // FIXED: {{^}}  struct item it = b->at[--b->n];
  // FIXED-NEXT: {{^}}  return it;
  struct item it = b->at[--b->n];
  return it;
}
