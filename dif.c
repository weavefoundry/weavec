#include "pre.h"
struct s { struct n *WEAVEC_OWNED *WEAVEC_COUNTED_BY(cap) WEAVEC_OWNED v; int len; int cap; };
struct n *WEAVEC_OWNED f(struct n *WEAVEC_OWNED a, struct n *WEAVEC_OWNED b) { struct n dummy = {0}; struct n *tail = &dummy; while (a && b) { if (a->v <= b->v) { tail->next = a; a = a->next; } else { tail->next = b; b = b->next; } tail = tail->next; } if (a) tail->next = a; else tail->next = b; return dummy.next; }
