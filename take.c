#include "pre.h"
struct s { struct n *WEAVEC_OWNED *WEAVEC_COUNTED_BY(cap) WEAVEC_OWNED v; int len; int cap; };
struct n *WEAVEC_OWNED f(struct n *WEAVEC_OWNED a, struct n *WEAVEC_OWNED b) { struct n *head = NULL, *tail = NULL; while (a && b) { struct n *n; if (a->v <= b->v) { n = a; a = a->next; } else { n = b; b = b->next; } n->next = NULL; if (tail) tail->next = n; else head = n; tail = n; } if (tail) tail->next = a ? a : b; else head = a ? a : b; return head; }
