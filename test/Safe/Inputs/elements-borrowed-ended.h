// What elements-borrowed-ended.c declares for other files (RFC 0072).
#include "elements-borrowed-containers.h"
struct node *WEAVEC_OWNED make(void);
struct holder { struct node *WEAVEC_BORROWED at; };
void set(struct holder *h, struct node *WEAVEC_KEPT_BY(h) n);
void put(struct node *WEAVEC_BORROWED *a, struct node *WEAVEC_KEPT_BY(a) n);

