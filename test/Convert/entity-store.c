// Entities in slots with generations, arrays of components and queries.
// RUN: %convert %s
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  uint32_t index, generation;
} Handle;

typedef struct {
  float x, y;
} Vec2;

typedef struct {
  char *name;
  Vec2 position, velocity;
  int health;
  Handle target;
  uint32_t generation;
  uint32_t next_free;
  bool alive;
} Entity;

typedef struct {
  Entity *items;
  uint32_t count, capacity, first_free, alive;
} Store;

enum { NONE = UINT32_MAX };

static void store_init(Store *s) { *s = (Store){.first_free = (uint32_t)NONE}; }

static Entity *store_get(Store *s, Handle h) {
  if (h.index >= s->count)
    return NULL;
  Entity *e = &s->items[h.index];
  return e->alive && e->generation == h.generation ? e : NULL;
}

static Handle store_add(Store *s, const char *name, Vec2 position) {
  uint32_t index;
  if (s->first_free != (uint32_t)NONE) {
    index = s->first_free;
    s->first_free = s->items[index].next_free;
  } else {
    if (s->count == s->capacity) {
      uint32_t capacity = s->capacity ? s->capacity * 2 : 4;
      Entity *items = realloc(s->items, capacity * sizeof *items);
      if (!items)
        abort();
      memset(items + s->capacity, 0, (capacity - s->capacity) * sizeof *items);
      s->items = items;
      s->capacity = capacity;
    }
    index = s->count++;
  }
  Entity *e = &s->items[index];
  e->name = strdup(name);
  e->position = position;
  e->velocity = (Vec2){0};
  e->health = 100;
  e->target = (Handle){(uint32_t)NONE, 0};
  e->alive = true;
  s->alive++;
  return (Handle){index, e->generation};
}

static bool store_remove(Store *s, Handle h) {
  Entity *e = store_get(s, h);
  if (!e)
    return false;
  free(e->name);
  e->name = NULL;
  e->alive = false;
  e->generation++;
  e->next_free = s->first_free;
  s->first_free = h.index;
  s->alive--;
  return true;
}

static void store_free(Store *s) {
  for (uint32_t i = 0; i < s->count; i++)
    free(s->items[i].name);
  free(s->items);
  store_init(s);
}

typedef bool Filter(const Entity *e, const void *context);

static uint32_t store_query(Store *s, Filter *filter, const void *context,
                            Handle *out, uint32_t limit) {
  uint32_t found = 0;
  for (uint32_t i = 0; i < s->count && found < limit; i++) {
    const Entity *e = &s->items[i];
    if (e->alive && filter(e, context))
      out[found++] = (Handle){i, e->generation};
  }
  return found;
}

struct circle {
  Vec2 center;
  float radius;
};
static bool in_circle(const Entity *e, const void *context) {
  const struct circle *c = context;
  float dx = e->position.x - c->center.x, dy = e->position.y - c->center.y;
  return dx * dx + dy * dy <= c->radius * c->radius;
}
static bool has_prefix(const Entity *e, const void *context) {
  const char *prefix = context;
  return strncmp(e->name, prefix, strlen(prefix)) == 0;
}

static void chase(Store *s, float dt) {
  for (uint32_t i = 0; i < s->count; i++) {
    Entity *e = &s->items[i];
    if (!e->alive)
      continue;
    const Entity *target = store_get(s, e->target);
    if (target) {
      float dx = target->position.x - e->position.x;
      float dy = target->position.y - e->position.y;
      float length = sqrtf(dx * dx + dy * dy);
      if (length > 0.01f)
        e->velocity = (Vec2){dx / length, dy / length};
    } else {
      e->velocity = (Vec2){0};
    }
    e->position.x += e->velocity.x * dt;
    e->position.y += e->velocity.y * dt;
  }
}

static void strike(Store *s, Handle attacker, int damage) {
  const Entity *a = store_get(s, attacker);
  Entity *t = a ? store_get(s, a->target) : NULL;
  if (!t) {
    puts("nothing to strike");
    return;
  }
  t->health -= damage;
  printf("%s hits %s (%d left)\n", a->name, t->name, t->health);
  if (t->health <= 0) {
    printf("%s falls\n", t->name);
    store_remove(s, a->target);
  }
}

static void print(Store *s) {
  for (uint32_t i = 0; i < s->count; i++) {
    Handle h = {i, s->items[i].generation};
    const Entity *e = store_get(s, h);
    if (e)
      printf("  %u.%u %-7s (%.2f, %.2f)\n", h.index, h.generation, e->name,
             (double)e->position.x, (double)e->position.y);
  }
}

int main(void) {
  Store s;
  store_init(&s);
  Handle hero = store_add(&s, "hero", (Vec2){0, 0});
  Handle orcs[5];
  for (int i = 0; i < 5; i++) {
    char name[16];
    snprintf(name, sizeof name, "orc%d", i);
    orcs[i] = store_add(&s, name, (Vec2){(float)i * 2 + 3, (float)i});
  }
  for (int i = 0; i < 5; i++)
    store_get(&s, orcs[i])->target = hero;
  store_get(&s, hero)->target = orcs[2];
  for (int i = 0; i < 4; i++)
    chase(&s, 0.5f);
  print(&s);
  for (int i = 0; i < 4; i++)
    strike(&s, hero, 40);
  Handle troll = store_add(&s, "troll", (Vec2){9, 9});
  printf("troll is %u.%u, the old orc %s\n", troll.index, troll.generation,
         store_get(&s, orcs[2]) ? "lives" : "is gone");
  Handle found[8];
  struct circle around = {{1, 1}, 4};
  uint32_t n = store_query(&s, in_circle, &around, found, 8);
  for (uint32_t i = 0; i < n; i++)
    printf("near: %s\n", store_get(&s, found[i])->name);
  n = store_query(&s, has_prefix, "orc", found, 8);
  printf("%u orcs of %u alive\n", n, s.alive);
  for (uint32_t i = 0; i < n; i++)
    assert(store_remove(&s, found[i]));
  assert(!store_remove(&s, orcs[0]));
  print(&s);
  store_free(&s);
  return 0;
}
