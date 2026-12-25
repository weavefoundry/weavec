#ifndef MEMORY_H
#define MEMORY_H
#include <stdlib.h>
#define GROW_CAPACITY(c) ((c) < 8 ? 8 : (c) * 2)
void *xrealloc(void *p, size_t size);
void *xmalloc(size_t size);
#endif
