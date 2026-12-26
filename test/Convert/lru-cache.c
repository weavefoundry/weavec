// A cache with a hash table and a list linked both ways.
// RUN: %convert %s
/* An LRU cache: a hash table whose entries are in a list by use. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Entry Entry;
struct Entry {
    char *key;
    char *value;
    Entry *chain;          /* next in the bucket */
    Entry *prev, *next;    /* by use */
};

typedef struct {
    Entry **buckets;
    size_t nbuckets;
    size_t count;
    size_t capacity;
    Entry *head;           /* most recent */
    Entry *tail;
    unsigned long hits, misses;
} Cache;

static size_t hash_string(const char *s)
{
    size_t h = 5381;
    while (*s)
        h = h * 33 + (unsigned char)*s++;
    return h;
}

Cache *cache_new(size_t capacity)
{
    Cache *c = calloc(1, sizeof(Cache));
    if (!c)
        return NULL;
    c->nbuckets = capacity * 2 + 1;
    c->buckets = calloc(c->nbuckets, sizeof(Entry *));
    if (!c->buckets) {
        free(c);
        return NULL;
    }
    c->capacity = capacity;
    return c;
}

static void entry_free(Entry *e)
{
    free(e->key);
    free(e->value);
    free(e);
}

static void list_remove(Cache *c, Entry *e)
{
    if (e->prev)
        e->prev->next = e->next;
    else
        c->head = e->next;
    if (e->next)
        e->next->prev = e->prev;
    else
        c->tail = e->prev;
    e->prev = e->next = NULL;
}

static void list_push_front(Cache *c, Entry *e)
{
    e->prev = NULL;
    e->next = c->head;
    if (c->head)
        c->head->prev = e;
    c->head = e;
    if (!c->tail)
        c->tail = e;
}

static Entry *find(const Cache *c, const char *key)
{
    Entry *e = c->buckets[hash_string(key) % c->nbuckets];
    while (e && strcmp(e->key, key) != 0)
        e = e->chain;
    return e;
}

static void evict(Cache *c)
{
    Entry *victim = c->tail;
    if (!victim)
        return;
    list_remove(c, victim);
    Entry **link = &c->buckets[hash_string(victim->key) % c->nbuckets];
    while (*link != victim)
        link = &(*link)->chain;
    *link = victim->chain;
    entry_free(victim);
    c->count--;
}

const char *cache_get(Cache *c, const char *key)
{
    Entry *e = find(c, key);
    if (!e) {
        c->misses++;
        return NULL;
    }
    c->hits++;
    list_remove(c, e);
    list_push_front(c, e);
    return e->value;
}

int cache_put(Cache *c, const char *key, const char *value)
{
    Entry *e = find(c, key);
    char *copy = strdup(value);
    if (!copy)
        return -1;
    if (e) {
        free(e->value);
        e->value = copy;
        list_remove(c, e);
        list_push_front(c, e);
        return 0;
    }
    if (c->count >= c->capacity)
        evict(c);
    e = calloc(1, sizeof(Entry));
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
    size_t b = hash_string(key) % c->nbuckets;
    e->chain = c->buckets[b];
    c->buckets[b] = e;
    list_push_front(c, e);
    c->count++;
    return 1;
}

void cache_free(Cache *c)
{
    if (!c)
        return;
    Entry *e = c->head;
    while (e) {
        Entry *next = e->next;
        entry_free(e);
        e = next;
    }
    free(c->buckets);
    free(c);
}

int main(void)
{
    Cache *c = cache_new(3);
    if (!c)
        return 1;
    char key[16], value[32];
    for (int i = 0; i < 6; i++) {
        snprintf(key, sizeof key, "k%d", i % 4);
        snprintf(value, sizeof value, "value-%d", i);
        printf("put %s -> %d\n", key, cache_put(c, key, value));
        const char *v = cache_get(c, "k0");
        printf("k0 = %s\n", v ? v : "(none)");
    }
    for (Entry *e = c->head; e; e = e->next)
        printf("%s=%s\n", e->key, e->value);
    printf("hits %lu misses %lu count %zu\n", c->hits, c->misses, c->count);
    cache_free(c);
    return 0;
}
