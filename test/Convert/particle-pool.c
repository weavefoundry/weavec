// Particles in a pool that grows by chunks, with a free list through them.
// RUN: %convert %s
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct particle {
  float x, y, vx, vy;
  int life;
  uint32_t generation;
  bool live;
  struct particle *next_free;
  struct particle *next_in_cell;
} particle;
typedef struct block {
  struct block *next;
  size_t n;
  particle items[16];
} block;
typedef struct pool {
  block *blocks;
  particle *free;
  size_t live, capacity;
} pool;
typedef struct handle {
  particle *p;
  uint32_t generation;
} handle;
enum { W = 4, H = 3 };
typedef struct world {
  pool pool;
  particle *cells[H][W];
  handle followed;
  unsigned seed;
  int hits;
} world;

static particle *pool_get(pool *p) {
  if (!p->free) {
    block *b = calloc(1, sizeof *b);
    if (!b)
      return NULL;
    b->n = sizeof b->items / sizeof b->items[0];
    for (size_t i = b->n; i-- > 0;) {
      b->items[i].next_free = p->free;
      p->free = &b->items[i];
    }
    b->next = p->blocks;
    p->blocks = b;
    p->capacity += b->n;
  }
  particle *got = p->free;
  p->free = got->next_free;
  uint32_t generation = got->generation + 1;
  memset(got, 0, sizeof *got);
  got->generation = generation;
  got->live = true;
  p->live++;
  return got;
}
static void pool_put(pool *p, particle *old) {
  if (!old->live)
    return;
  old->live = false;
  old->next_free = p->free;
  p->free = old;
  p->live--;
}
static void pool_destroy(pool *p) {
  while (p->blocks) {
    block *b = p->blocks;
    p->blocks = b->next;
    free(b);
  }
  memset(p, 0, sizeof *p);
}
static particle *resolve(handle h) {
  return h.p && h.p->live && h.p->generation == h.generation ? h.p : NULL;
}

static float rnd(world *w) {
  w->seed = w->seed * 1103515245u + 12345u;
  return (float)(w->seed >> 16 & 0x7fff) / 32768.0f;
}
static handle spawn(world *w, float x, float y) {
  particle *p = pool_get(&w->pool);
  if (!p)
    return (handle){0};
  p->x = x;
  p->y = y;
  p->vx = rnd(w) - 0.5f;
  p->vy = rnd(w) - 0.5f;
  p->life = 3 + (int)(rnd(w) * 8);
  return (handle){p, p->generation};
}
static void place(world *w, particle *p) {
  int cx = (int)p->x, cy = (int)p->y;
  if (cx < 0 || cx >= W || cy < 0 || cy >= H) {
    pool_put(&w->pool, p);
    return;
  }
  p->next_in_cell = w->cells[cy][cx];
  w->cells[cy][cx] = p;
}
static void step(world *w) {
  memset(w->cells, 0, sizeof w->cells);
  for (block *b = w->pool.blocks; b; b = b->next)
    for (size_t i = 0; i < b->n; i++) {
      particle *p = &b->items[i];
      if (!p->live)
        continue;
      if (--p->life == 0) {
        pool_put(&w->pool, p);
        continue;
      }
      p->x += p->vx;
      p->y += p->vy;
      place(w, p);
    }
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++)
      for (particle *a = w->cells[y][x]; a; a = a->next_in_cell)
        for (particle *b = a->next_in_cell; b; b = b->next_in_cell) {
          float dx = a->x - b->x, dy = a->y - b->y;
          if (dx * dx + dy * dy < 0.02f) {
            w->hits++;
            float t = a->vx;
            a->vx = b->vx;
            b->vx = t;
          }
        }
}

int main(void) {
  world *w = calloc(1, sizeof *w);
  if (!w)
    return 1;
  w->seed = 7;
  for (int i = 0; i < 40; i++) {
    float x = 1.0f + rnd(w) * 2;
    float y = 1.0f + rnd(w);
    handle h = spawn(w, x, y);
    if (i == 20)
      w->followed = h;
  }
  for (int t = 0; t < 12; t++) {
    step(w);
    const particle *f = resolve(w->followed);
    printf("%d: %zu of %zu, %d hits, ", t, w->pool.live, w->pool.capacity,
           w->hits);
    if (f)
      printf("followed at %.2f %.2f\n", (double)f->x, (double)f->y);
    else
      printf("followed is gone\n");
    if (t % 4 == 3)
      for (int i = 0; i < 5; i++)
        spawn(w, 2, 1.5f);
  }
  pool_destroy(&w->pool);
  free(w);
  return 0;
}
