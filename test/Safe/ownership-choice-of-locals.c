// RFC 0043 amendment 206: a local that was filled through `i == 0 ? &a : &b`
// is lent for that call only, so that it needs no null after its block moved.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify %s
// expected-no-diagnostics
#include <stdlib.h>
#include <weavec.h>
struct node { int n; };
struct box { struct node *WEAVEC_OWNED a, *WEAVEC_OWNED b; };
void show(int n);
static int make(struct node *WEAVEC_OWNED *out) {
  *out = calloc(1, sizeof **out);
  return *out != NULL;
}
struct box *WEAVEC_OWNED fill(void) {
  struct node *WEAVEC_OWNED first = NULL, *WEAVEC_OWNED second = NULL;
  for (int i = 0; i < 2; i++)
    make(i == 0 ? &first : &second);
  struct box *p = calloc(1, sizeof *p);
  if (!p) {
    free(first);
    free(second);
    return NULL;
  }
  p->a = first ? first : second;
  p->b = first ? second : NULL;
  show(1);
  return p;
}
