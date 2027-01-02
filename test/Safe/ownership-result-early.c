// RFC 0063 amendment 8: a return before anything took the block needs no
// comparison of what may have followed it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
#include <stdlib.h>
#include <weavec.h>
struct node { struct node *WEAVEC_OWNED next; struct node *prev,*parent; struct node *WEAVEC_OWNED first; struct node *last; int v; };
int push(struct node *WEAVEC_ESCAPES p, struct node *WEAVEC_OWNED_IF(return != 0) c) {
  if (p->v) return 0;
  if (p->last) p->last->next = c; else p->first = c;
  p->last = c;
  return 1; }
