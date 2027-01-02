// RFC 0043: a hash map with open addressing, written as a C programmer would,
// with no annotation but the owners and the counts; it runs clean.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

/* Open addressing; slots are structs in one array, each with an owned key. */
struct slot {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL key;
  int value;
};
struct map {
  struct slot *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) slots;
  size_t cap, len;
};

static size_t hash(const char *WEAVEC_NULL_TERMINATED s) {
  size_t h = 5381;
  while (*s)
    h = h * 33 + (unsigned char)*s++;
  return h;
}

static size_t find_slot(const struct map *m, const char *WEAVEC_NULL_TERMINATED key) {
  size_t i = hash(key) & (m->cap - 1);
  while (m->slots[i].key && strcmp(m->slots[i].key, key) != 0)
    i = (i + 1) & (m->cap - 1);
  return i;
}

void map_free(struct map *WEAVEC_DROPS m) {
  for (size_t i = 0; i < m->cap; i++) {
    free(m->slots[i].key);
    m->slots[i].key = NULL;
  }
  free(m->slots);
  m->slots = NULL;
  m->cap = m->len = 0;
}

static int map_grow(struct map *m) {
  size_t cap = m->cap ? 2 * m->cap : 8;
  struct slot *slots = calloc(cap, sizeof *slots);
  if (!slots)
    return -1;
  struct map bigger = {.slots = slots, .cap = cap, .len = m->len};
  for (size_t i = 0; i < m->cap; i++) {
    if (!m->slots[i].key)
      continue;
    size_t j = find_slot(&bigger, m->slots[i].key);
    bigger.slots[j].value = m->slots[i].value;
    bigger.slots[j].key = m->slots[i].key;
    m->slots[i].key = NULL;
  }
  free(m->slots);
  *m = bigger;
  return 0;
}

int map_set(struct map *m, const char *WEAVEC_NULL_TERMINATED key, int value) {
  if ((m->len + 1) * 4 > m->cap * 3 && map_grow(m) < 0)
    return -1;
  size_t i = find_slot(m, key);
  if (!m->slots[i].key) {
    m->slots[i].key = strdup(key);
    if (!m->slots[i].key)
      return -1;
    m->len++;
  }
  m->slots[i].value = value;
  return 0;
}

int main(void) {
  struct map m = {0};
  char buf[16];
  for (int i = 0; i < 50; i++) {
    snprintf(buf, sizeof buf, "k%d", i);
    if (map_set(&m, buf, i) < 0)
      break;
  }
  printf("%zu %d\n", m.len, m.slots[find_slot(&m, "k7")].value);
  map_free(&m);
  return 0;
}
