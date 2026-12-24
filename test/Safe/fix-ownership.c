// RFC 0043 amendment 18, RFC 0049: the fixes of ownership's errors that are
// certain: an element given up is set to null in the next statement, and a
// function that empties what its parameter points to says WEAVEC_DROPS.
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
// FIX: 5 edits in 1 files; 4 errors before, 0 after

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

// FIXED: take(struct item *WEAVEC_DROPS it) {
char *WEAVEC_OWNED take(struct item *it) {
  char *WEAVEC_OWNED name = it->name;
  it->name = NULL;
  return name;
}
void fill(struct item *it);
char *WEAVEC_OWNED make(void) {
  struct item it = {0};
  fill(&it);
  return take(&it);
}
