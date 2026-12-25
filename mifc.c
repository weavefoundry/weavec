#include "pre.h"
struct s { struct n *WEAVEC_OWNED *WEAVEC_COUNTED_BY(cap) WEAVEC_OWNED v; int len; int cap; };
struct n *WEAVEC_OWNED f(struct n *WEAVEC_OWNED a, struct n *WEAVEC_OWNED b) { struct n *head = NULL; struct n *WEAVEC_OWNED *tail = &head; while (a && b) { if (a->v <= b->v) { *tail = a; a = a->next; } else { *tail = b; b = b->next; } tail = &(*tail)->next; *tail = NULL; } if (a) *tail = a; else *tail = b; return head; }
