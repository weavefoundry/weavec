#include "pre.h"
struct s { struct n *WEAVEC_OWNED *WEAVEC_COUNTED_BY(cap) WEAVEC_OWNED v; int len; int cap; };
struct n *WEAVEC_OWNED f(struct n *WEAVEC_OWNED a, struct n *WEAVEC_OWNED b) { if (!a) return b; if (!b) return a; if (a->v > b->v) { struct n *t = a; a = b; b = t; } struct n *p = a; while (p->next && b) { if (p->next->v > b->v) { struct n *t = p->next; p->next = b; b = t; } p = p->next; } if (b) p->next = b; return a; }
