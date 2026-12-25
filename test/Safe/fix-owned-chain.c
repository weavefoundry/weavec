// RFC 0061 §6: an owner is judged when nothing is left to write: a chain of
// owners (a parameter, its caller's local, a field) is finished. And RFC 0064
// §5: what a function releases where a count is zero is a share.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: %weavec fix %t/f.c -- | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/f.c
#include <stdlib.h>
#include <weavec.h>

// FIX: 0 after

struct entry { char *name; };

// FIXED: {{^}}static void drop(struct entry *WEAVEC_OWNED *WEAVEC_OWNED list, int count) {
static void drop(struct entry **list, int count) {
  for (int i = 0; i < count; i++) {
    free(list[i]->name);
    free(list[i]);
  }
  free(list);
}

// FIXED: {{^}}struct entry *WEAVEC_OWNED make(void) {
struct entry *make(void) {
  struct entry *e = calloc(1, sizeof *e);
  if (e != NULL)
    e->name = calloc(4, 1);
  return e;
}

int main(void) {
  // (What it goes to says what is in it: RFC 0043 amendment 23.)
  // FIXED: {{^}}  struct entry **all = calloc(2, sizeof *all);
  struct entry **all = calloc(2, sizeof *all);
  if (all == NULL)
    return 1;
  all[0] = make();
  all[1] = make();
  drop(all, 2);
  return 0;
}

// A reference count: what gives a share up owns it.
// FIXED: {{^}}struct shared { int WEAVEC_REFCOUNT references; };
struct shared { int references; };
// FIXED: {{^}}void put(struct shared *WEAVEC_OWNED s) {
void put(struct shared *s) {
  if (--s->references == 0)
    free(s);
}
