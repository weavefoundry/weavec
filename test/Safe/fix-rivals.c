// RFC 0061 §2: where nothing tells which of the places that hold one block
// owns it, the fix is a choice, and none is written.
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdlib.h>
#include <weavec.h>

struct item { int v; };
struct pair { struct item *first, *second; };
// CHECK: note: choice: declare 'WEAVEC_OWNED' the one of 'pair::second' and 'pair::first' that the block is released from; the others are references
void both(struct pair *p) {
  struct item *i = malloc(sizeof *i);
  p->first = i;
  p->second = i;
}
