#include "pre.h"
struct s { struct n *WEAVEC_OWNED *WEAVEC_COUNTED_BY(cap) WEAVEC_OWNED v; int len; int cap; };
struct n *WEAVEC_OWNED f(struct n *WEAVEC_OWNED h) { struct n *sorted = NULL; while (h) { struct n *n = h; h = h->next; if (!sorted || n->v < sorted->v) { n->next = sorted; sorted = n; } else { struct n *p = sorted; while (p->next && p->next->v <= n->v) p = p->next; n->next = p->next; p->next = n; } } return sorted; }
