#include "arena.h"
#include <stdlib.h>
#include <string.h>

struct arena_block {
    struct arena_block *next;
    size_t used, size;
    char data[];
};

void arena_init(struct arena *a)
{
    a->blocks = NULL;
    a->total = 0;
}

char *arena_strdup(struct arena *a, const char *s, size_t n)
{
    struct arena_block *b = a->blocks;
    if (!b || b->size - b->used < n + 1) {
        size_t size = n + 1 > 1024 ? n + 1 : 1024;
        b = malloc(sizeof *b + size);
        if (!b)
            return NULL;
        b->size = size;
        b->used = 0;
        b->next = a->blocks;
        a->blocks = b;
    }
    char *p = b->data + b->used;
    memcpy(p, s, n);
    p[n] = '\0';
    b->used += n + 1;
    a->total += n + 1;
    return p;
}

void arena_free(struct arena *a)
{
    struct arena_block *b = a->blocks;
    while (b) {
        struct arena_block *next = b->next;
        free(b);
        b = next;
    }
    a->blocks = NULL;
}
