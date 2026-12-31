// An open-addressing map that owns what it is given by a callback, with
// iterators.
// RUN: %convert %s
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char *key;
  void *value;
  uint32_t hash;
  bool dead;
} Slot;

typedef struct {
  Slot *slots;
  size_t cap;
  size_t live;
  size_t used;
  void (*free_value)(void *);
  void *(*copy_value)(const void *);
} Map;

typedef struct {
  const Map *map;
  size_t at;
  const char *key;
  void *value;
} Iter;

static uint32_t hash_of(const char *s) {
  uint32_t h = 2166136261u;
  while (*s != '\0') {
    h ^= (unsigned char)*s++;
    h *= 16777619u;
  }
  return h;
}

static char *dup_text(const char *s) {
  char *p = malloc(strlen(s) + 1);
  if (!p)
    exit(1);
  return strcpy(p, s);
}

static void map_init(Map *m, void (*free_value)(void *),
                     void *(*copy_value)(const void *)) {
  *m = (Map){.free_value = free_value, .copy_value = copy_value};
}

static size_t probe(const Slot *slots, size_t cap, const char *key,
                    uint32_t hash, bool *found) {
  size_t i = hash & (cap - 1);
  size_t first = cap;
  *found = false;
  for (;;) {
    const Slot *s = &slots[i];
    if (s->key == NULL && !s->dead)
      return first != cap ? first : i;
    if (s->dead) {
      if (first == cap)
        first = i;
    } else if (s->hash == hash && strcmp(s->key, key) == 0) {
      *found = true;
      return i;
    }
    i = (i + 1) & (cap - 1);
  }
}

static void map_resize(Map *m, size_t cap) {
  Slot *slots = calloc(cap, sizeof *slots);
  if (!slots)
    exit(1);
  for (size_t i = 0; i < m->cap; i++) {
    Slot *old = &m->slots[i];
    if (old->key == NULL)
      continue;
    bool found;
    size_t to = probe(slots, cap, old->key, old->hash, &found);
    slots[to] = *old;
  }
  free(m->slots);
  m->slots = slots;
  m->cap = cap;
  m->used = m->live;
}

static bool map_put(Map *m, const char *key, void *value) {
  if ((m->used + 1) * 4 > m->cap * 3)
    map_resize(m, m->cap == 0             ? 8
                  : m->live * 2 >= m->cap ? m->cap * 2
                                          : m->cap);
  uint32_t hash = hash_of(key);
  bool found;
  size_t i = probe(m->slots, m->cap, key, hash, &found);
  Slot *s = &m->slots[i];
  if (found) {
    m->free_value(s->value);
    s->value = value;
    return false;
  }
  if (!s->dead)
    m->used++;
  s->key = dup_text(key);
  s->value = value;
  s->hash = hash;
  s->dead = false;
  m->live++;
  return true;
}

static void *map_get(const Map *m, const char *key) {
  if (m->cap == 0)
    return NULL;
  bool found;
  size_t i = probe(m->slots, m->cap, key, hash_of(key), &found);
  return found ? m->slots[i].value : NULL;
}

static bool map_remove(Map *m, const char *key) {
  if (m->cap == 0)
    return false;
  bool found;
  size_t i = probe(m->slots, m->cap, key, hash_of(key), &found);
  if (!found)
    return false;
  Slot *s = &m->slots[i];
  free(s->key);
  m->free_value(s->value);
  s->key = NULL;
  s->value = NULL;
  s->dead = true;
  m->live--;
  return true;
}

static void *map_take(Map *m, const char *key) {
  if (m->cap == 0)
    return NULL;
  bool found;
  size_t i = probe(m->slots, m->cap, key, hash_of(key), &found);
  if (!found)
    return NULL;
  Slot *s = &m->slots[i];
  void *value = s->value;
  s->value = NULL;
  free(s->key);
  s->key = NULL;
  s->dead = true;
  m->live--;
  return value;
}

static void map_free(Map *m) {
  for (size_t i = 0; i < m->cap; i++) {
    if (m->slots[i].key != NULL) {
      free(m->slots[i].key);
      m->free_value(m->slots[i].value);
    }
  }
  free(m->slots);
  m->slots = NULL;
  m->cap = m->live = m->used = 0;
}

static Iter map_iter(const Map *m) { return (Iter){.map = m}; }
static bool iter_next(Iter *it) {
  while (it->at < it->map->cap) {
    const Slot *s = &it->map->slots[it->at++];
    if (s->key != NULL) {
      it->key = s->key;
      it->value = s->value;
      return true;
    }
  }
  return false;
}

static void map_union(Map *into, const Map *from) {
  Iter it = map_iter(from);
  while (iter_next(&it))
    if (map_get(into, it.key) == NULL)
      map_put(into, it.key, into->copy_value(it.value));
}

static void map_intersect(Map *m, const Map *with) {
  for (size_t i = 0; i < m->cap; i++) {
    Slot *s = &m->slots[i];
    if (s->key == NULL || map_get(with, s->key) != NULL)
      continue;
    free(s->key);
    m->free_value(s->value);
    *s = (Slot){.dead = true};
    m->live--;
  }
}

struct account {
  char *owner;
  int cents;
};
static struct account *account_new(const char *owner, int cents) {
  struct account *a = malloc(sizeof *a);
  if (!a)
    exit(1);
  a->owner = dup_text(owner);
  a->cents = cents;
  return a;
}
static void account_free(void *p) {
  struct account *a = p;
  if (a != NULL) {
    free(a->owner);
    free(a);
  }
}
static void *account_copy(const void *p) {
  const struct account *a = p;
  return account_new(a->owner, a->cents);
}

static int by_key(const void *a, const void *b) {
  const char *const *x = a;
  const char *const *y = b;
  return strcmp(*x, *y);
}
static void show(const char *title, const Map *m) {
  const char **keys = malloc((m->live + 1) * sizeof *keys);
  if (!keys)
    exit(1);
  size_t n = 0;
  Iter it = map_iter(m);
  while (iter_next(&it))
    keys[n++] = it.key;
  qsort(keys, n, sizeof *keys, by_key);
  printf("%s (%zu/%zu/%zu):", title, m->live, m->used, m->cap);
  for (size_t i = 0; i < n; i++) {
    const struct account *a = map_get(m, keys[i]);
    printf(" %s=%s/%d", keys[i], a->owner, a->cents);
  }
  puts("");
  free(keys);
}

int main(void) {
  Map a, b;
  map_init(&a, account_free, account_copy);
  map_init(&b, account_free, account_copy);
  char key[16];
  for (int i = 0; i < 20; i++) {
    snprintf(key, sizeof key, "k%d", i);
    map_put(i % 3 == 0 ? &b : &a, key,
            account_new(i % 2 ? "ann" : "bob", i * 100));
  }
  show("a", &a);
  show("b", &b);
  for (int i = 0; i < 20; i += 4) {
    snprintf(key, sizeof key, "k%d", i);
    printf("%s: %d\n", key, map_remove(&a, key));
  }
  printf("again: %d\n", map_put(&a, "k1", account_new("cat", 1)));
  map_union(&a, &b);
  show("union", &a);
  map_intersect(&a, &b);
  show("intersect", &a);
  struct account *taken = map_take(&a, "k3");
  if (taken != NULL) {
    taken->cents += 5;
    map_put(&b, "moved", taken);
  }
  for (int i = 0; i < 40; i++) {
    snprintf(key, sizeof key, "t%d", i);
    map_put(&a, key, account_new("tmp", i));
    if (i >= 3) {
      snprintf(key, sizeof key, "t%d", i - 3);
      map_remove(&a, key);
    }
  }
  show("a", &a);
  show("b", &b);
  map_free(&a);
  map_free(&b);
}
