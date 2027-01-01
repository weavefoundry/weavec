#include "engine.h"
#include <stdlib.h>
struct engine *WEAVEC_OWNED engine_new(void) { return calloc(1, sizeof(struct engine)); }
void engine_stop(struct engine *WEAVEC_OWNED *e) { free(*e); *e = NULL; }
