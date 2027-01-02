// A hash table with chains that grows.
// RUN: %convert %s
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Open addressing, linear probing, tombstones. */
typedef struct {
  char *key;
  int value;
  bool used;
  bool dead;
} Slot;

typedef struct {
  Slot *slots;
  size_t capacity;
  size_t count;
  size_t filled;
} HashMap;

static uint64_t hash(const char *s) {
  uint64_t h = 1469598103934665603ULL;
  for (; *s; s++) {
    h ^= (unsigned char)*s;
    h *= 1099511628211ULL;
  }
  return h;
}

static Slot *find_slot(Slot *slots, size_t capacity, const char *key) {
  size_t i = hash(key) & (capacity - 1);
  Slot *tomb = NULL;
  for (;;) {
    Slot *slot = &slots[i];
    if (!slot->used) {
      if (!slot->dead)
        return tomb ? tomb : slot;
      if (!tomb)
        tomb = slot;
    } else if (strcmp(slot->key, key) == 0) {
      return slot;
    }
    i = (i + 1) & (capacity - 1);
  }
}

static bool grow(HashMap *map) {
  size_t capacity = map->capacity ? map->capacity * 2 : 8;
  Slot *slots = calloc(capacity, sizeof(Slot));
  if (!slots)
    return false;
  for (size_t i = 0; i < map->capacity; i++) {
    Slot *old = &map->slots[i];
    if (!old->used)
      continue;
    Slot *slot = find_slot(slots, capacity, old->key);
    *slot = *old;
  }
  free(map->slots);
  map->slots = slots;
  map->capacity = capacity;
  map->filled = map->count;
  return true;
}

bool map_set(HashMap *map, const char *key, int value) {
  if ((map->filled + 1) * 4 > map->capacity * 3 && !grow(map))
    return false;
  Slot *slot = find_slot(map->slots, map->capacity, key);
  if (!slot->used) {
    char *copy = strdup(key);
    if (!copy)
      return false;
    if (!slot->dead)
      map->filled++;
    slot->key = copy;
    slot->used = true;
    slot->dead = false;
    map->count++;
  }
  slot->value = value;
  return true;
}

bool map_get(const HashMap *map, const char *key, int *value) {
  if (map->capacity == 0)
    return false;
  Slot *slot = find_slot(map->slots, map->capacity, key);
  if (!slot->used)
    return false;
  *value = slot->value;
  return true;
}

bool map_delete(HashMap *map, const char *key) {
  if (map->capacity == 0)
    return false;
  Slot *slot = find_slot(map->slots, map->capacity, key);
  if (!slot->used)
    return false;
  free(slot->key);
  slot->key = NULL;
  slot->used = false;
  slot->dead = true;
  map->count--;
  return true;
}

void map_free(HashMap *map) {
  for (size_t i = 0; i < map->capacity; i++)
    if (map->slots[i].used)
      free(map->slots[i].key);
  free(map->slots);
  *map = (HashMap){0};
}

int main(void) {
  HashMap map = {0};
  char key[16];
  for (int i = 0; i < 100; i++) {
    snprintf(key, sizeof key, "key%d", i);
    if (!map_set(&map, key, i * i))
      return 1;
  }
  for (int i = 0; i < 100; i += 2) {
    snprintf(key, sizeof key, "key%d", i);
    map_delete(&map, key);
  }
  map_set(&map, "key2", -1);
  int value = 0;
  printf("%zu", map.count);
  for (int i = 0; i < 6; i++) {
    snprintf(key, sizeof key, "key%d", i);
    if (map_get(&map, key, &value))
      printf(" %s=%d", key, value);
  }
  printf("\n");
  map_free(&map);
  return 0;
}
