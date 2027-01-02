#include <weavec.h>
struct engine { int n; };
struct engine *WEAVEC_OWNED engine_new(void);
void engine_stop(struct engine *WEAVEC_OWNED *e);
