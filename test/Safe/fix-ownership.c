// RFC 0043 amendment 19, RFC 0049: owner-slot's fix is certain: an element
// given up is assigned in the next statement.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/bag.c
// RUN: %weavec_cc --weavec-fix -- %weavec_cc -fweavec-safe -c %t/bag.c -o %t/bag.o 2>&1 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/bag.c
// RUN: %weavec_cc -fsyntax-only -fweavec-safe %t/bag.c
#include <stdlib.h>
#include <weavec.h>

struct item { char *WEAVEC_OWNED name; int v; };
struct bag {
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at;
  size_t n;
};
// FIX: 4 edits in 1 files; 3 errors before, 0 after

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
struct item last(struct bag *b) {
  // FIXED: {{^}}  struct item it = b->at[--b->n];
  // FIXED-NEXT: {{^}}  b->at[b->n] = (struct item){0};
  struct item it = b->at[--b->n];
  return it;
}
