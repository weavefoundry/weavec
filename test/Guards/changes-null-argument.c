// RFC 0062: what a call returns may point into each argument that is
// WEAVEC_LIFETIMEBOUND, and into nothing where the argument is null.
// RUN: %weavec_cc -O1 -fweavec-safe -c %s -o %t.o
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  int v;
};
struct set {
  struct node *WEAVEC_OWNED head;
};
const struct node *set_next(const struct set *s WEAVEC_LIFETIMEBOUND,
                            const struct node *n WEAVEC_LIFETIMEBOUND);
void show(int v);
void each(const struct set *s) {
  for (const struct node *n = set_next(s, 0); n; n = set_next(s, n))
    show(n->v);
}
