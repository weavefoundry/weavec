#include "pre.h"
struct s { struct n *WEAVEC_OWNED *WEAVEC_COUNTED_BY(cap) WEAVEC_OWNED v; int len; int cap; };
struct n *WEAVEC_OWNED mg(struct n *WEAVEC_OWNED a, struct n *WEAVEC_OWNED b);
struct n *WEAVEC_OWNED f(struct n *WEAVEC_OWNED h) { if (!h || !h->next) return h; struct n *slow = h, *fast = h->next; while (fast && fast->next) { slow = slow->next; fast = fast->next->next; } struct n *b = slow->next; slow->next = NULL; h = f(h); b = f(b); return mg(h, b); }
