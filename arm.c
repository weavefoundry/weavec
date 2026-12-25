#include "pre.h"
struct s { struct n *WEAVEC_OWNED *WEAVEC_COUNTED_BY(cap) WEAVEC_OWNED v; int len; int cap; };
struct n *WEAVEC_OWNED f(struct n *WEAVEC_OWNED a, struct n *WEAVEC_OWNED b) { struct n *r; if (!a) return b; if (!b) return a; if (a->v <= b->v) { r = a; r->next = f(a->next, b); } else { r = b; r->next = f(a, b->next); } return r; }
