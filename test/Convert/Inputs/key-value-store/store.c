#include "store.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct entry {
    struct entry *next;
    uint32_t hash;
    char *key;
    char *value;
};

/* What a change replaced: `old` is NULL where there was no value. */
struct undo {
    struct undo *next;
    char *key;
    char *old;
};

struct store {
    struct entry **table;
    size_t size;
    size_t used;
    struct undo *log;
    bool recording;
};

static uint32_t hash_key(const char *key)
{
    uint32_t h = 2166136261u;
    for (; *key; key++) {
        h ^= (unsigned char)*key;
        h *= 16777619u;
    }
    return h;
}

struct store *store_open(void)
{
    struct store *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->size = 8;
    s->table = calloc(s->size, sizeof *s->table);
    if (!s->table) {
        free(s);
        return NULL;
    }
    return s;
}

static void entry_free(struct entry *e)
{
    free(e->key);
    free(e->value);
    free(e);
}

static void undo_clear(struct store *s)
{
    while (s->log) {
        struct undo *u = s->log;
        s->log = u->next;
        free(u->key);
        free(u->old);
        free(u);
    }
}

void store_close(struct store *s)
{
    if (!s)
        return;
    for (size_t i = 0; i < s->size; i++) {
        struct entry *e = s->table[i];
        while (e) {
            struct entry *next = e->next;
            entry_free(e);
            e = next;
        }
    }
    undo_clear(s);
    free(s->table);
    free(s);
}

static struct entry **find(const struct store *s, const char *key, uint32_t hash)
{
    struct entry **link = &s->table[hash & (s->size - 1)];
    while (*link && ((*link)->hash != hash || strcmp((*link)->key, key) != 0))
        link = &(*link)->next;
    return link;
}

static int grow(struct store *s)
{
    size_t size = s->size * 2;
    struct entry **table = calloc(size, sizeof *table);
    if (!table)
        return -1;
    for (size_t i = 0; i < s->size; i++) {
        struct entry *e = s->table[i];
        while (e) {
            struct entry *next = e->next;
            struct entry **slot = &table[e->hash & (size - 1)];
            e->next = *slot;
            *slot = e;
            e = next;
        }
    }
    free(s->table);
    s->table = table;
    s->size = size;
    return 0;
}

static int record(struct store *s, const char *key, const char *old)
{
    if (!s->recording)
        return 0;
    struct undo *u = calloc(1, sizeof *u);
    if (!u)
        return -1;
    u->key = strdup(key);
    if (old)
        u->old = strdup(old);
    if (!u->key || (old && !u->old)) {
        free(u->key);
        free(u->old);
        free(u);
        return -1;
    }
    u->next = s->log;
    s->log = u;
    return 0;
}

int store_put(struct store *s, const char *key, const char *value)
{
    uint32_t hash = hash_key(key);
    struct entry **link = find(s, key, hash);
    struct entry *e = *link;
    if (record(s, key, e ? e->value : NULL) < 0)
        return -1;
    char *copy = strdup(value);
    if (!copy)
        return -1;
    if (e) {
        free(e->value);
        e->value = copy;
        return 0;
    }
    if (s->used * 4 >= s->size * 3) {
        if (grow(s) < 0) {
            free(copy);
            return -1;
        }
        link = find(s, key, hash);
    }
    e = malloc(sizeof *e);
    if (!e) {
        free(copy);
        return -1;
    }
    e->key = strdup(key);
    if (!e->key) {
        free(copy);
        free(e);
        return -1;
    }
    e->value = copy;
    e->hash = hash;
    e->next = NULL;
    *link = e;
    s->used++;
    return 1;
}

const char *store_get(const struct store *s, const char *key)
{
    struct entry *e = *find(s, key, hash_key(key));
    return e ? e->value : NULL;
}

bool store_del(struct store *s, const char *key)
{
    struct entry **link = find(s, key, hash_key(key));
    struct entry *e = *link;
    if (!e || record(s, key, e->value) < 0)
        return false;
    *link = e->next;
    entry_free(e);
    s->used--;
    return true;
}

size_t store_count(const struct store *s)
{
    return s->used;
}

void store_each(const struct store *s, store_visit visit, void *ctx)
{
    for (size_t i = 0; i < s->size; i++)
        for (const struct entry *e = s->table[i]; e; e = e->next)
            if (!visit(e->key, e->value, ctx))
                return;
}

struct pairs {
    const char **items;
    size_t n;
};

static bool collect(const char *key, const char *value, void *ctx)
{
    struct pairs *p = ctx;
    p->items[p->n * 2] = key;
    p->items[p->n * 2 + 1] = value;
    p->n++;
    return true;
}

static int by_key(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

int store_dump(const struct store *s, struct buf *out)
{
    struct pairs p = { calloc(s->used ? s->used * 2 : 1, sizeof(char *)), 0 };
    if (!p.items)
        return -1;
    store_each(s, collect, &p);
    qsort(p.items, p.n, 2 * sizeof(char *), by_key);
    int rc = 0;
    for (size_t i = 0; i < p.n && rc == 0; i++)
        rc = buf_printf(out, "%s=%s\n", p.items[i * 2], p.items[i * 2 + 1]);
    free(p.items);
    return rc;
}

int store_begin(struct store *s)
{
    if (s->recording)
        return -1;
    s->recording = true;
    return 0;
}

void store_commit(struct store *s)
{
    undo_clear(s);
    s->recording = false;
}

void store_rollback(struct store *s)
{
    s->recording = false;
    while (s->log) {
        struct undo *u = s->log;
        s->log = u->next;
        if (u->old)
            store_put(s, u->key, u->old);
        else
            store_del(s, u->key);
        free(u->key);
        free(u->old);
        free(u);
    }
}
