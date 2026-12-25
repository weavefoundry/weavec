#include "pre.h"
struct s { struct n *WEAVEC_OWNED *WEAVEC_COUNTED_BY(cap) WEAVEC_OWNED v; int len; int cap; };
struct n *WEAVEC_OWNED f(struct s *s, int i) { if (i < 0 || i >= s->len) return NULL; struct n *n = s->v[i]; for (int j = i; j < s->len - 1; j++) s->v[j] = s->v[j + 1]; s->len--; s->v[s->len] = NULL; return n; }
