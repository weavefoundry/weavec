// RFC 0043 amendment 90: a function that a header declares says that the link it
// returns is below its parameter.
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %t/list.c
//--- list.h
#include <weavec.h>
struct entry {
  struct entry *WEAVEC_OWNED next;
  int key;
};
struct entry *WEAVEC_OWNED *unsaid(struct entry *e);
struct entry *WEAVEC_OWNED *said(struct entry *e WEAVEC_LIFETIMEBOUND);
//--- list.c
#include "list.h"
WEAVEC_SAFE_FILE;
struct entry *WEAVEC_OWNED *unsaid(struct entry *e) {
  return &e->next; // expected-error {{'e' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
}
struct entry *WEAVEC_OWNED *said(struct entry *e WEAVEC_LIFETIMEBOUND) {
  return &e->next;
}
