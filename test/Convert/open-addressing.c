// A hash table with open addressing and control bytes: hash, equality and
// destructors are functions of a table, and a table that grows copies its
// struct.
// RUN: %convert %s
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { GROUP = 8 };
#define EMPTY 0x80u
#define GONE 0xFEu

struct type {
  uint64_t (*hash)(const void *key);
  bool (*equal)(const void *a, const void *b);
  void (*free_key)(void *key);
  void (*free_value)(void *value);
};
struct slot {
  void *key, *value;
};
struct map {
  const struct type *type;
  unsigned char *ctrl;
  struct slot *slots;
  size_t cap, used, gone;
};
static bool map_alloc(struct map *m, size_t cap) {
  unsigned char *ctrl = malloc(cap);
  struct slot *slots = calloc(cap, sizeof *slots);
  if (!ctrl || !slots) {
    free(ctrl);
    free(slots);
    return false;
  }
  memset(ctrl, EMPTY, cap);
  m->ctrl = ctrl;
  m->slots = slots;
  m->cap = cap;
  m->used = m->gone = 0;
  return true;
}
struct map *map_new(const struct type *type) {
  struct map *m = calloc(1, sizeof *m);
  if (!m)
    return NULL;
  m->type = type;
  if (!map_alloc(m, GROUP)) {
    free(m);
    return NULL;
  }
  return m;
}
void map_free(struct map *m) {
  if (!m)
    return;
  for (size_t i = 0; i < m->cap; i++) {
    if (m->ctrl[i] & 0x80)
      continue;
    if (m->type->free_key)
      m->type->free_key(m->slots[i].key);
    if (m->type->free_value)
      m->type->free_value(m->slots[i].value);
  }
  free(m->slots);
  free(m->ctrl);
  free(m);
}
static ptrdiff_t map_find(const struct map *m, const void *key, uint64_t h) {
  size_t mask = m->cap / GROUP - 1;
  for (size_t g = (h >> 7) & mask, step = 0; step <= mask;
       g = (g + ++step) & mask) {
    const unsigned char *c = m->ctrl + g * GROUP;
    bool empty = false;
    for (size_t i = 0; i < GROUP; i++) {
      if (c[i] == (h & 0x7F) &&
          m->type->equal(m->slots[g * GROUP + i].key, key))
        return (ptrdiff_t)(g * GROUP + i);
      empty |= c[i] == EMPTY;
    }
    if (empty)
      return -1;
  }
  return -1;
}
static size_t map_place(const struct map *m, uint64_t h) {
  size_t mask = m->cap / GROUP - 1;
  for (size_t g = (h >> 7) & mask, step = 0;; g = (g + ++step) & mask)
    for (size_t i = 0; i < GROUP; i++)
      if (m->ctrl[g * GROUP + i] & 0x80)
        return g * GROUP + i;
}
static bool map_grow(struct map *m) {
  struct map old = *m;
  size_t cap = old.used * 2 > old.cap ? old.cap * 2 : old.cap;
  if (!map_alloc(m, cap)) {
    *m = old;
    return false;
  }
  for (size_t i = 0; i < old.cap; i++) {
    if (old.ctrl[i] & 0x80)
      continue;
    uint64_t h = m->type->hash(old.slots[i].key);
    size_t at = map_place(m, h);
    m->ctrl[at] = h & 0x7F;
    m->slots[at] = old.slots[i];
    m->used++;
  }
  free(old.ctrl);
  free(old.slots);
  return true;
}
/* Takes both; returns false if there was no room, and then it took neither. */
bool map_put(struct map *m, void *key, void *value) {
  uint64_t h = m->type->hash(key);
  ptrdiff_t at = map_find(m, key, h);
  if (at >= 0) {
    struct slot *s = &m->slots[at];
    if (m->type->free_value)
      m->type->free_value(s->value);
    if (m->type->free_key)
      m->type->free_key(key);
    s->value = value;
    return true;
  }
  if ((m->used + m->gone + 1) * 8 > m->cap * 7 && !map_grow(m))
    return false;
  size_t i = map_place(m, h);
  if (m->ctrl[i] == GONE)
    m->gone--;
  m->ctrl[i] = h & 0x7F;
  m->slots[i].key = key;
  m->slots[i].value = value;
  m->used++;
  return true;
}
void *map_get(const struct map *m, const void *key) {
  ptrdiff_t at = map_find(m, key, m->type->hash(key));
  return at < 0 ? NULL : m->slots[at].value;
}
/* Gives the value back to the caller. */
void *map_take(struct map *m, const void *key) {
  ptrdiff_t at = map_find(m, key, m->type->hash(key));
  if (at < 0)
    return NULL;
  struct slot *s = &m->slots[at];
  void *value = s->value;
  if (m->type->free_key)
    m->type->free_key(s->key);
  s->key = s->value = NULL;
  m->ctrl[at] = GONE;
  m->used--;
  m->gone++;
  return value;
}
static uint64_t hash_text(const void *key) {
  uint64_t h = 1469598103934665603u;
  for (const char *p = key; *p; p++)
    h = (h ^ (unsigned char)*p) * 1099511628211u;
  return h ^ (h >> 29);
}
static bool equal_text(const void *a, const void *b) {
  return strcmp(a, b) == 0;
}
static const struct type words = {hash_text, equal_text, free, free};

static char *copy(const char *s) {
  size_t n = strlen(s) + 1;
  char *c = malloc(n);
  if (c)
    memcpy(c, s, n);
  return c;
}
static bool put_number(struct map *m, const char *word, int n) {
  char *key = copy(word);
  int *value = malloc(sizeof *value);
  if (!key || !value) {
    free(key);
    free(value);
    return false;
  }
  *value = n;
  if (!map_put(m, key, value)) {
    free(key);
    free(value);
    return false;
  }
  return true;
}
int main(void) {
  struct map *m = map_new(&words);
  if (!m)
    return 1;
  char word[16];
  for (int i = 0; i < 60; i++) {
    snprintf(word, sizeof word, "w%d", i * 7 % 45);
    if (!put_number(m, word, i)) {
      map_free(m);
      return 1;
    }
  }
  printf("%zu of %zu\n", m->used, m->cap);
  long sum = 0;
  for (int i = 0; i < 45; i += 3) {
    snprintf(word, sizeof word, "w%d", i);
    int *value = map_take(m, word);
    if (value)
      sum += *value;
    free(value);
  }
  const int *left = map_get(m, "w1");
  printf("%zu left, %zu gone, sum %ld, w1 %d, w3 %s\n", m->used, m->gone, sum,
         left ? *left : -1, map_get(m, "w3") ? "there" : "gone");
  map_free(m);
  return 0;
}
