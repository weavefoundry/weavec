// A pointer converted to a number, given to a function beside what it changes
// (the compiler crashed).
// RUN: %weavec_cc -fweavec-safe -fsyntax-only -Xclang -verify %s
// expected-no-diagnostics
#include <stdint.h>
#include <stdlib.h>
#include <weavec.h>

struct list {
  struct list *WEAVEC_OWNED next;
  uintptr_t made_at;
};
void add(struct list *l, uintptr_t site);
int first(struct list *l) {
  static const long site = 0;
  struct list *n = l->next;
  add(n, (uintptr_t)&site);
  add(l, (uintptr_t)l);
  return l->next != NULL;
}
