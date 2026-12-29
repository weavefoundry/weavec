struct slice { const char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(length) at; size_t length; };
struct text { char *WEAVEC_OWNED WEAVEC_COUNTED_BY(length) at; size_t length; };
void e1(struct text *t, struct slice *o);
struct slice e2(struct text *t);
struct slice e3(struct text *t WEAVEC_LIFETIMEBOUND);
void e4(struct text *WEAVEC_KEPT_BY(o) t, struct slice *o);
const char *e5(struct text *t, const char *u WEAVEC_LIFETIMEBOUND, int n);
struct doc { struct text t; struct slice all; };
void e6(struct doc *d);
