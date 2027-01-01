// RFC 0043 amendment 304: a function of another file that takes a `void *`
// does not reach the members of a block. Those that were moved out are null
// when it has the block.
// RUN: %weavec_cc -O2 -fweavec-safe -c %s -o %t.o
// RUN: %weavec_cc -O2 -fweavec-safe -DLIBRARY -c %s -o %t.lib.o
// RUN: %weavec_cc %t.o %t.lib.o -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O0 -fweavec-safe -c %s -o %t.full.o
// RUN: %weavec_cc %t.full.o %t.lib.o -o %t.full && %t.full | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct names {
  char *WEAVEC_OWNED first;
  char *WEAVEC_OWNED last;
};
struct person {
  int age;
  struct names names;
  char *WEAVEC_OWNED town;
};
void xfree(void *WEAVEC_OWNED block);
struct person *WEAVEC_OWNED last_freed(void);

#ifdef LIBRARY
// Keeps the last block, to see what it has.
static void *WEAVEC_OWNED kept;
void xfree(void *WEAVEC_OWNED block) {
  free(kept);
  kept = block;
}
struct person *WEAVEC_OWNED last_freed(void) {
  void *block = kept;
  kept = NULL;
  return block;
}
#else
static void person_free(struct person *WEAVEC_OWNED p) {
  xfree(p->names.first);
  xfree(p->names.last);
  xfree(p->town);
  xfree(p);
}
int main(void) {
  struct person *p = calloc(1, sizeof *p);
  if (p == NULL)
    return 1;
  p->names.first = malloc(8);
  p->names.last = malloc(8);
  p->town = malloc(8);
  person_free(p);
  p = last_freed();
  // CHECK: first null, last null, town null
  printf("first %s, last %s, town %s\n", p->names.first ? "left" : "null",
         p->names.last ? "left" : "null", p->town ? "left" : "null");
  free(p->names.first);
  free(p->names.last);
  free(p->town);
  free(p);
}
#endif
