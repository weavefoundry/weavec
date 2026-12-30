// RFC 0043: a hash map with owned keys and chained entries, written as a C programmer would,
// with no annotation but the owners and the counts; it runs clean.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

/* Separate chaining, owned keys and values. */
struct entry {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL key;
  int value;
  struct entry *WEAVEC_OWNED next;
};
struct map {
  struct entry *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(nbuckets) buckets;
  size_t nbuckets;
  size_t size;
};

static uint64_t hash(const char *WEAVEC_NULL_TERMINATED s) {
  uint64_t h = 1469598103934665603u;
  for (; *s; s++)
    h = (h ^ (unsigned char)*s) * 1099511628211u;
  return h;
}

static void entry_free(struct entry *WEAVEC_OWNED e) {
  if (e) {
    free(e->key);
    entry_free(e->next);
  }
  free(e);
}

int map_init(struct map *WEAVEC_DROPS m) {
  for (size_t i = 0; i < m->nbuckets; i++)
    entry_free(m->buckets[i]);
  free(m->buckets);
  m->buckets = NULL;
  m->nbuckets = 0;
  m->size = 0;
  return 0;
}

struct map map_new(void) {
  struct map m = {0};
  return m;
}

void map_free(struct map *WEAVEC_DROPS m) {
  for (size_t i = 0; i < m->nbuckets; i++) {
    struct entry *WEAVEC_OWNED e = m->buckets[i];
    m->buckets[i] = NULL;
    while (e) {
      struct entry *WEAVEC_OWNED next = e->next;
      e->next = NULL;
      entry_free(e);
      e = next;
    }
  }
  free(m->buckets);
  m->buckets = NULL;
  m->nbuckets = m->size = 0;
}

static int map_grow(struct map *m) {
  size_t n = m->nbuckets ? m->nbuckets * 2 : 16;
  struct entry *WEAVEC_OWNED *b = calloc(n, sizeof *b);
  if (!b)
    return -1;
  for (size_t i = 0; i < m->nbuckets; i++) {
    struct entry *WEAVEC_OWNED e = m->buckets[i];
    m->buckets[i] = NULL;
    while (e) {
      struct entry *WEAVEC_OWNED next = e->next;
      size_t slot = e->key ? hash(e->key) % n : 0;
      e->next = b[slot];
      b[slot] = e;
      e = next;
    }
  }
  free(m->buckets);
  m->buckets = b;
  m->nbuckets = n;
  return 0;
}

int map_put(struct map *m, const char *WEAVEC_NULL_TERMINATED key, int value) {
  if (m->size >= m->nbuckets && map_grow(m) != 0)
    return -1;
  size_t slot = hash(key) % m->nbuckets;
  for (struct entry *e = m->buckets[slot]; e; e = e->next) {
    if (e->key && strcmp(e->key, key) == 0) {
      e->value = value;
      return 0;
    }
  }
  struct entry *e = calloc(1, sizeof *e);
  if (!e)
    return -1;
  e->key = strdup(key);
  if (!e->key) {
    entry_free(e);
    return -1;
  }
  e->value = value;
  e->next = m->buckets[slot];
  m->buckets[slot] = e;
  m->size++;
  return 1;
}

int map_get(const struct map *m, const char *WEAVEC_NULL_TERMINATED key, int *out) {
  if (m->nbuckets == 0)
    return 0;
  for (const struct entry *e = m->buckets[hash(key) % m->nbuckets]; e; e = e->next) {
    if (e->key && strcmp(e->key, key) == 0) {
      *out = e->value;
      return 1;
    }
  }
  return 0;
}

int map_del(struct map *m, const char *WEAVEC_NULL_TERMINATED key) {
  if (m->nbuckets == 0)
    return 0;
  struct entry *WEAVEC_OWNED *link = &m->buckets[hash(key) % m->nbuckets];
  while (*link) {
    struct entry *e = *link;
    if (e->key && strcmp(e->key, key) == 0) {
      struct entry *WEAVEC_OWNED dead = *link;
      *link = dead->next;
      dead->next = NULL;
      entry_free(dead);
      m->size--;
      return 1;
    }
    link = &e->next;
  }
  return 0;
}

int main(void) {
  struct map m = map_new();
  char buf[16];
  for (int i = 0; i < 100; i++) {
    snprintf(buf, sizeof buf, "k%d", i);
    if (map_put(&m, buf, i) < 0) {
      map_free(&m);
      return 1;
    }
  }
  int v = 0;
  if (map_get(&m, "k42", &v))
    printf("%d\n", v);
  map_del(&m, "k42");
  printf("%d %zu\n", map_get(&m, "k42", &v), m.size);
  map_free(&m);
  return 0;
}
