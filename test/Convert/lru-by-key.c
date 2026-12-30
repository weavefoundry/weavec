// A cache whose entries are in a list by their use and in a table by their key:
// the list is what frees them all, so it owns them (RFC 0061, amendment 56).
// RUN: %convert %s
// A cache with a byte budget: a hash table of entries that are also in a
// doubly linked list by use, with statistics and an eviction callback.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct entry entry;
struct entry {
  entry *next_in_bucket;
  entry *prev, *next;
  char *key;
  unsigned char *data;
  size_t size;
  unsigned hits;
};

typedef void (*evict_fn)(void *user, const char *key, size_t size);

typedef struct cache {
  entry **buckets;
  size_t nbuckets, count;
  entry *newest, *oldest;
  size_t used, budget;
  evict_fn on_evict;
  void *user;
  unsigned long hits, misses, evictions;
} cache;

static uint32_t hash_key(const char *key) {
  uint32_t h = 2166136261u;
  for (; *key; ++key)
    h = (h ^ (unsigned char)*key) * 16777619u;
  return h;
}

cache *cache_new(size_t budget, evict_fn on_evict, void *user) {
  cache *c = calloc(1, sizeof *c);
  if (!c)
    return NULL;
  c->nbuckets = 8;
  c->buckets = calloc(c->nbuckets, sizeof *c->buckets);
  if (!c->buckets) {
    free(c);
    return NULL;
  }
  c->budget = budget;
  c->on_evict = on_evict;
  c->user = user;
  return c;
}

static void unlink_use(cache *c, entry *e) {
  if (e->prev)
    e->prev->next = e->next;
  else
    c->newest = e->next;
  if (e->next)
    e->next->prev = e->prev;
  else
    c->oldest = e->prev;
  e->prev = e->next = NULL;
}

static void push_use(cache *c, entry *e) {
  e->prev = NULL;
  e->next = c->newest;
  if (c->newest)
    c->newest->prev = e;
  else
    c->oldest = e;
  c->newest = e;
}

static entry **slot_of(cache *c, const char *key) {
  entry **slot = &c->buckets[hash_key(key) % c->nbuckets];
  while (*slot && strcmp((*slot)->key, key) != 0)
    slot = &(*slot)->next_in_bucket;
  return slot;
}

static void entry_free(entry *e) {
  free(e->key);
  free(e->data);
  free(e);
}

static void cache_drop(cache *c, entry **slot) {
  entry *e = *slot;
  *slot = e->next_in_bucket;
  unlink_use(c, e);
  c->used -= e->size;
  c->count--;
  entry_free(e);
}

static bool cache_grow(cache *c) {
  size_t n = c->nbuckets * 2;
  entry **buckets = calloc(n, sizeof *buckets);
  if (!buckets)
    return false;
  for (size_t i = 0; i < c->nbuckets; ++i) {
    entry *e = c->buckets[i];
    while (e) {
      entry *next = e->next_in_bucket;
      size_t at = hash_key(e->key) % n;
      e->next_in_bucket = buckets[at];
      buckets[at] = e;
      e = next;
    }
  }
  free(c->buckets);
  c->buckets = buckets;
  c->nbuckets = n;
  return true;
}

static void cache_shrink(cache *c) {
  while (c->used > c->budget && c->oldest) {
    entry *victim = c->oldest;
    if (c->on_evict)
      c->on_evict(c->user, victim->key, victim->size);
    c->evictions++;
    cache_drop(c, slot_of(c, victim->key));
  }
}

bool cache_put(cache *c, const char *key, const void *data, size_t size) {
  unsigned char *copy = malloc(size ? size : 1);
  if (!copy)
    return false;
  memcpy(copy, data, size);
  entry **slot = slot_of(c, key);
  entry *e = *slot;
  if (e) {
    free(e->data);
    c->used -= e->size;
    e->data = copy;
    e->size = size;
    c->used += size;
    unlink_use(c, e);
    push_use(c, e);
  } else {
    e = calloc(1, sizeof *e);
    if (!e) {
      free(copy);
      return false;
    }
    e->key = strdup(key);
    if (!e->key) {
      free(copy);
      free(e);
      return false;
    }
    e->data = copy;
    e->size = size;
    *slot = e;
    push_use(c, e);
    c->used += size;
    if (++c->count > c->nbuckets)
      cache_grow(c);
  }
  cache_shrink(c);
  return true;
}

const unsigned char *cache_get(cache *c, const char *key, size_t *size) {
  entry *e = *slot_of(c, key);
  if (!e) {
    c->misses++;
    return NULL;
  }
  c->hits++;
  e->hits++;
  if (c->newest != e) {
    unlink_use(c, e);
    push_use(c, e);
  }
  if (size)
    *size = e->size;
  return e->data;
}

bool cache_remove(cache *c, const char *key) {
  entry **slot = slot_of(c, key);
  if (!*slot)
    return false;
  cache_drop(c, slot);
  return true;
}

void cache_free(cache *c) {
  if (!c)
    return;
  entry *e = c->newest;
  while (e) {
    entry *next = e->next;
    entry_free(e);
    e = next;
  }
  free(c->buckets);
  free(c);
}

struct log {
  char text[256];
  size_t len;
};

static void note_eviction(void *user, const char *key, size_t size) {
  struct log *log = user;
  int n = snprintf(log->text + log->len, sizeof log->text - log->len, "%s:%zu ",
                   key, size);
  if (n > 0 && (size_t)n < sizeof log->text - log->len)
    log->len += (size_t)n;
}

int main(void) {
  struct log log = {0};
  cache *c = cache_new(64, note_eviction, &log);
  if (!c)
    return 1;
  char key[16];
  for (int i = 0; i < 20; ++i) {
    snprintf(key, sizeof key, "k%d", i);
    char value[32];
    int n = snprintf(value, sizeof value, "value-%d", i * i);
    if (n < 0 || !cache_put(c, key, value, (size_t)n + 1))
      return 1;
    if (i % 3 == 0)
      cache_get(c, "k0", NULL);
  }
  size_t size = 0;
  const unsigned char *data = cache_get(c, "k0", &size);
  printf("k0 = %.*s (%zu)\n", (int)size, data ? (const char *)data : "none",
         size);
  printf("removed %d %d\n", cache_remove(c, "k19"), cache_remove(c, "k1"));
  printf("%zu entries, %zu bytes, %lu hits, %lu misses, %lu evictions\n",
         c->count, c->used, c->hits, c->misses, c->evictions);
  printf("evicted %s\n", log.text);
  for (const entry *e = c->newest; e; e = e->next)
    printf("%s ", e->key);
  putchar('\n');
  cache_free(c);
  return 0;
}
