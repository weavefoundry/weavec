#ifndef ARENA_H
#define ARENA_H
#include <stddef.h>
struct arena_block;
struct arena {
    struct arena_block *blocks;
    size_t total;
};
void arena_init(struct arena *a);
char *arena_strdup(struct arena *a, const char *s, size_t n);
void arena_free(struct arena *a);
#endif
