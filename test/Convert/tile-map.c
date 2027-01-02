// A map of tiles that are made when they are looked at, kept in chunks,
// with units that walk on them.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define SIDE 8
typedef struct unit unit;
typedef struct chunk {
  int cx, cy;
  unsigned char ground[SIDE][SIDE];
  unit *here; /* the units that stand in this chunk */
  struct chunk *next_in_bucket;
  struct chunk *newer, *older; /* by when they were used */
} chunk;
struct unit {
  int id, x, y;
  chunk *in;
  unit *next, *prev;
};
typedef struct world {
  chunk *buckets[16];
  chunk *newest, *oldest;
  size_t loaded, limit;
  unsigned seed;
  int next_id, made, dropped;
} world;
static unsigned where(int cx, int cy) {
  return ((unsigned)cx * 31u + (unsigned)cy * 17u) % 16u;
}
static unsigned char noise(const world *w, int x, int y) {
  unsigned h = w->seed ^ ((unsigned)x * 73856093u) ^ ((unsigned)y * 19349663u);
  h ^= h >> 13;
  h *= 0x5bd1e995u;
  h ^= h >> 15;
  return (unsigned char)(h % 4);
}
static void unlink_age(world *w, chunk *c) {
  if (c->newer)
    c->newer->older = c->older;
  else
    w->newest = c->older;
  if (c->older)
    c->older->newer = c->newer;
  else
    w->oldest = c->newer;
  c->newer = c->older = NULL;
}
static void touch(world *w, chunk *c) {
  if (w->newest == c)
    return;
  unlink_age(w, c);
  c->older = w->newest;
  if (w->newest)
    w->newest->newer = c;
  else
    w->oldest = c;
  w->newest = c;
}
static bool evict(world *w) {
  for (chunk *c = w->oldest; c; c = c->newer) {
    if (c->here)
      continue;
    unlink_age(w, c);
    chunk **at = &w->buckets[where(c->cx, c->cy)];
    while (*at != c)
      at = &(*at)->next_in_bucket;
    *at = c->next_in_bucket;
    free(c);
    w->loaded--;
    w->dropped++;
    return true;
  }
  return false;
}
static chunk *chunk_at(world *w, int cx, int cy) {
  unsigned slot = where(cx, cy);
  for (chunk *c = w->buckets[slot]; c; c = c->next_in_bucket)
    if (c->cx == cx && c->cy == cy) {
      touch(w, c);
      return c;
    }
  while (w->loaded >= w->limit && evict(w))
    ;
  chunk *c = calloc(1, sizeof *c);
  if (!c)
    return NULL;
  c->cx = cx;
  c->cy = cy;
  for (int y = 0; y < SIDE; y++)
    for (int x = 0; x < SIDE; x++)
      c->ground[y][x] = noise(w, cx * SIDE + x, cy * SIDE + y);
  c->next_in_bucket = w->buckets[slot];
  w->buckets[slot] = c;
  c->older = w->newest;
  if (w->newest)
    w->newest->newer = c;
  else
    w->oldest = c;
  w->newest = c;
  w->loaded++;
  w->made++;
  return c;
}
static int floor_div(int a, int b) {
  return a >= 0 ? a / b : -((-a + b - 1) / b);
}
static int ground(world *w, int x, int y) {
  int cx = floor_div(x, SIDE), cy = floor_div(y, SIDE);
  chunk *c = chunk_at(w, cx, cy);
  return c ? c->ground[y - cy * SIDE][x - cx * SIDE] : -1;
}
static void leave(unit *u) {
  if (u->prev)
    u->prev->next = u->next;
  else
    u->in->here = u->next;
  if (u->next)
    u->next->prev = u->prev;
  u->in = NULL;
  u->next = u->prev = NULL;
}
static void enter(unit *u, chunk *c) {
  u->in = c;
  u->prev = NULL;
  u->next = c->here;
  if (c->here)
    c->here->prev = u;
  c->here = u;
}
static unit *spawn(world *w, int x, int y) {
  chunk *c = chunk_at(w, floor_div(x, SIDE), floor_div(y, SIDE));
  if (!c)
    return NULL;
  unit *u = calloc(1, sizeof *u);
  if (!u)
    return NULL;
  u->id = ++w->next_id;
  u->x = x;
  u->y = y;
  enter(u, c);
  return u;
}
static bool step(world *w, unit *u, int dx, int dy) {
  int x = u->x + dx, y = u->y + dy;
  if (ground(w, x, y) == 0)
    return false;
  chunk *c = chunk_at(w, floor_div(x, SIDE), floor_div(y, SIDE));
  if (!c)
    return false;
  u->x = x;
  u->y = y;
  if (c != u->in) {
    leave(u);
    enter(u, c);
  }
  return true;
}
static void unit_free(unit *u) {
  leave(u);
  free(u);
}
static void world_clear(world *w) {
  while (w->newest) {
    chunk *c = w->newest;
    while (c->here)
      unit_free(c->here);
    unlink_age(w, c);
    chunk **at = &w->buckets[where(c->cx, c->cy)];
    while (*at != c)
      at = &(*at)->next_in_bucket;
    *at = c->next_in_bucket;
    free(c);
    w->loaded--;
  }
}
int main(void) {
  world w = {.limit = 4, .seed = 42};
  unit *units[3];
  for (int i = 0; i < 3; i++)
    units[i] = spawn(&w, i * 5 - 4, i * 3);
  static const int dirs[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
  int moved = 0;
  for (int turn = 0; turn < 200; turn++)
    for (int i = 0; i < 3; i++)
      if (units[i] && step(&w, units[i], dirs[(turn / 7 + i) % 4][0],
                           dirs[(turn / 7 + i) % 4][1]))
        moved++;
  for (int i = 0; i < 3; i++)
    if (units[i])
      printf("unit %d at %d,%d\n", units[i]->id, units[i]->x, units[i]->y);
  int sum = 0;
  for (int y = -20; y < 20; y += 3)
    for (int x = -20; x < 20; x += 3)
      sum += ground(&w, x, y);
  printf("moved %d, sum %d, made %d, dropped %d, loaded %zu\n", moved, sum,
         w.made, w.dropped, w.loaded);
  if (units[1])
    unit_free(units[1]);
  world_clear(&w);
  printf("left %zu\n", w.loaded);
  return 0;
}
