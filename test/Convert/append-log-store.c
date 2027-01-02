// A key-value store over a log that is compacted.
// RUN: %convert %s
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SEGMENT_SIZE = 256, BUCKETS = 8 };

struct segment {
  int id;
  size_t used;
  struct segment *older;
  unsigned char bytes[SEGMENT_SIZE];
};

struct entry {
  char *key;
  const struct segment *where;
  size_t offset;
  struct entry *next;
};

struct store {
  struct segment *newest;
  struct entry *buckets[BUCKETS];
  int next_id;
  size_t live, dead;
};

static unsigned hash(const char *s) {
  unsigned h = 5381;
  while (*s)
    h = h * 33 ^ (unsigned char)*s++;
  return h;
}

static struct segment *segment_add(struct store *s) {
  struct segment *g = calloc(1, sizeof *g);
  if (!g)
    abort();
  g->id = s->next_id++;
  g->older = s->newest;
  s->newest = g;
  return g;
}

static size_t record_size(const unsigned char *at) {
  return 2 + (size_t)at[0] + at[1];
}

static size_t segment_append(struct segment *g, const char *key,
                             const char *value) {
  const size_t k = strlen(key), v = strlen(value), offset = g->used;
  g->bytes[offset] = (unsigned char)k;
  g->bytes[offset + 1] = (unsigned char)v;
  memcpy(g->bytes + offset + 2, key, k);
  memcpy(g->bytes + offset + 2 + k, value, v);
  g->used += 2 + k + v;
  return offset;
}

static struct entry **find(struct store *s, const char *key) {
  struct entry **at = &s->buckets[hash(key) % BUCKETS];
  while (*at && strcmp((*at)->key, key))
    at = &(*at)->next;
  return at;
}

static bool store_put(struct store *s, const char *key, const char *value) {
  const size_t need = 2 + strlen(key) + strlen(value);
  if (strlen(key) > 255 || strlen(value) > 255 || need > SEGMENT_SIZE)
    return false;
  struct segment *g = s->newest;
  if (!g || g->used + need > SEGMENT_SIZE)
    g = segment_add(s);
  const size_t offset = segment_append(g, key, value);
  struct entry **at = find(s, key);
  if (*at) {
    s->dead += record_size((*at)->where->bytes + (*at)->offset);
  } else {
    struct entry *e = calloc(1, sizeof *e);
    if (!e)
      abort();
    e->key = strdup(key);
    *at = e;
  }
  (*at)->where = g;
  (*at)->offset = offset;
  s->live += need;
  return true;
}

static bool store_get(struct store *s, const char *key, char *out,
                      size_t size) {
  const struct entry *e = *find(s, key);
  if (!e)
    return false;
  const unsigned char *r = e->where->bytes + e->offset;
  size_t n = r[1];
  if (n >= size)
    n = size - 1;
  memcpy(out, r + 2 + r[0], n);
  out[n] = '\0';
  return true;
}

static bool store_delete(struct store *s, const char *key) {
  struct entry **at = find(s, key);
  struct entry *e = *at;
  if (!e)
    return false;
  s->dead += record_size(e->where->bytes + e->offset);
  *at = e->next;
  free(e->key);
  free(e);
  return true;
}

static void segments_free(struct segment *g) {
  while (g) {
    struct segment *older = g->older;
    free(g);
    g = older;
  }
}

static void store_compact(struct store *s) {
  struct segment *old = s->newest;
  s->newest = NULL;
  s->live = s->dead = 0;
  for (int b = 0; b < BUCKETS; b++)
    for (struct entry *e = s->buckets[b]; e; e = e->next) {
      const unsigned char *r = e->where->bytes + e->offset;
      const size_t size = record_size(r);
      struct segment *g = s->newest;
      if (!g || g->used + size > SEGMENT_SIZE)
        g = segment_add(s);
      memcpy(g->bytes + g->used, r, size);
      e->where = g;
      e->offset = g->used;
      g->used += size;
      s->live += size;
    }
  segments_free(old);
}

static void store_free(struct store *s) {
  for (int b = 0; b < BUCKETS; b++) {
    struct entry *e = s->buckets[b];
    while (e) {
      struct entry *next = e->next;
      free(e->key);
      free(e);
      e = next;
    }
  }
  segments_free(s->newest);
  memset(s, 0, sizeof *s);
}

static int segments(const struct store *s) {
  int n = 0;
  for (const struct segment *g = s->newest; g; g = g->older)
    n++;
  return n;
}

int main(void) {
  struct store s = {0};
  char key[16], value[64], out[64];
  for (int round = 0; round < 6; round++)
    for (int i = 0; i < 20; i++) {
      snprintf(key, sizeof key, "key%d", i);
      snprintf(value, sizeof value, "value %d of round %d", i, round);
      store_put(&s, key, value);
    }
  printf("%d segments, %zu live, %zu dead\n", segments(&s), s.live, s.dead);
  for (int i = 0; i < 20; i += 3) {
    snprintf(key, sizeof key, "key%d", i);
    printf("%d", store_delete(&s, key));
  }
  printf("%d\n", store_delete(&s, "nothing"));
  store_compact(&s);
  printf("%d segments, %zu live, %zu dead\n", segments(&s), s.live, s.dead);
  for (int i = 0; i < 5; i++) {
    snprintf(key, sizeof key, "key%d", i);
    printf("%s=%s\n", key, store_get(&s, key, out, sizeof out) ? out : "none");
  }
  store_put(&s, "key1", "new");
  store_get(&s, "key1", out, sizeof out);
  printf("%s %d\n", out, store_get(&s, "key3", out, 4));
  store_free(&s);
  return 0;
}
