// The things of a world in a quadtree: blocks split, move and are searched.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  double x, y;
} Vec;
typedef struct {
  Vec min, max;
} Box;
typedef struct Body {
  int id;
  Vec at, speed;
  char *label;
} Body;
#define LEAF_MAX 3
typedef struct Quad {
  Box box;
  Body **bodies;
  size_t n, cap;
  struct Quad *child[4];
} Quad;
typedef struct {
  Body **all;
  size_t n, cap;
  Quad *root;
} World;

static bool inside(Box b, Vec p) {
  return p.x >= b.min.x && p.x < b.max.x && p.y >= b.min.y && p.y < b.max.y;
}
static bool overlap(Box a, Box b) {
  return a.min.x < b.max.x && b.min.x < a.max.x && a.min.y < b.max.y &&
         b.min.y < a.max.y;
}
static Quad *quad_new(Box box) {
  Quad *q = calloc(1, sizeof *q);
  if (q)
    q->box = box;
  return q;
}
static void quad_free(Quad *q) {
  if (!q)
    return;
  for (int i = 0; i < 4; i++)
    quad_free(q->child[i]);
  free(q->bodies);
  free(q);
}
static bool quad_add(Quad *q, Body *b);
static bool split(Quad *q) {
  Vec mid = {(q->box.min.x + q->box.max.x) / 2,
             (q->box.min.y + q->box.max.y) / 2};
  for (int i = 0; i < 4; i++) {
    Box box = q->box;
    if (i & 1)
      box.min.x = mid.x;
    else
      box.max.x = mid.x;
    if (i & 2)
      box.min.y = mid.y;
    else
      box.max.y = mid.y;
    q->child[i] = quad_new(box);
    if (!q->child[i])
      return false;
  }
  for (size_t i = 0; i < q->n; i++)
    for (int k = 0; k < 4; k++)
      if (inside(q->child[k]->box, q->bodies[i]->at)) {
        quad_add(q->child[k], q->bodies[i]);
        break;
      }
  free(q->bodies);
  q->bodies = NULL;
  q->n = q->cap = 0;
  return true;
}
static bool quad_add(Quad *q, Body *b) {
  if (!inside(q->box, b->at))
    return false;
  if (q->child[0]) {
    for (int k = 0; k < 4; k++)
      if (quad_add(q->child[k], b))
        return true;
    return false;
  }
  if (q->n == q->cap) {
    size_t cap = q->cap ? q->cap * 2 : 2;
    Body **grown = realloc(q->bodies, cap * sizeof *grown);
    if (!grown)
      return false;
    q->bodies = grown;
    q->cap = cap;
  }
  q->bodies[q->n++] = b;
  if (q->n > LEAF_MAX && q->box.max.x - q->box.min.x > 1)
    return split(q);
  return true;
}
static int quad_query(const Quad *q, Box range,
                      void (*hit)(const Body *, void *), void *ctx) {
  if (!q || !overlap(q->box, range))
    return 0;
  int found = 0;
  for (size_t i = 0; i < q->n; i++)
    if (inside(range, q->bodies[i]->at)) {
      hit(q->bodies[i], ctx);
      found++;
    }
  for (int k = 0; k < 4; k++)
    found += quad_query(q->child[k], range, hit, ctx);
  return found;
}
static int depth(const Quad *q) {
  int best = 0;
  if (!q)
    return 0;
  for (int k = 0; k < 4; k++) {
    int d = depth(q->child[k]);
    if (d > best)
      best = d;
  }
  return best + 1;
}
static Body *world_add(World *w, double x, double y, double vx, double vy,
                       const char *label) {
  if (w->n == w->cap) {
    size_t cap = w->cap ? w->cap * 2 : 4;
    Body **grown = realloc(w->all, cap * sizeof *grown);
    if (!grown)
      return NULL;
    w->all = grown;
    w->cap = cap;
  }
  Body *b = malloc(sizeof *b);
  if (!b)
    return NULL;
  *b = (Body){
      .id = (int)w->n, .at = {x, y}, .speed = {vx, vy}, .label = strdup(label)};
  return w->all[w->n++] = b;
}
static void rebuild(World *w) {
  Quad *fresh = quad_new((Box){{0, 0}, {64, 64}});
  if (!fresh)
    return;
  for (size_t i = 0; i < w->n; i++)
    quad_add(fresh, w->all[i]);
  quad_free(w->root);
  w->root = fresh;
}
static void step(World *w) {
  for (size_t i = 0; i < w->n; i++) {
    Body *b = w->all[i];
    b->at.x += b->speed.x;
    b->at.y += b->speed.y;
    if (b->at.x < 0 || b->at.x >= 64) {
      b->speed.x = -b->speed.x;
      b->at.x += 2 * b->speed.x;
    }
    if (b->at.y < 0 || b->at.y >= 64) {
      b->speed.y = -b->speed.y;
      b->at.y += 2 * b->speed.y;
    }
  }
  rebuild(w);
}
static void world_remove(World *w, int id) {
  for (size_t i = 0; i < w->n; i++) {
    if (w->all[i]->id != id)
      continue;
    Body *gone = w->all[i];
    memmove(&w->all[i], &w->all[i + 1], (w->n - i - 1) * sizeof *w->all);
    w->n--;
    free(gone->label);
    free(gone);
    rebuild(w);
    return;
  }
}
static void world_free(World *w) {
  quad_free(w->root);
  for (size_t i = 0; i < w->n; i++) {
    free(w->all[i]->label);
    free(w->all[i]);
  }
  free(w->all);
}
struct tally {
  int count;
  char names[128];
};
static void note(const Body *b, void *ctx) {
  struct tally *t = ctx;
  size_t used = strlen(t->names);
  snprintf(t->names + used, sizeof t->names - used, "%s%s",
           t->count++ ? "," : "", b->label);
}
int main(void) {
  World w = {0};
  for (int i = 0; i < 24; i++) {
    char label[16];
    snprintf(label, sizeof label, "b%d", i);
    world_add(&w, (i * 13) % 64, (i * 29) % 64, (i % 5) - 2, (i % 3) - 1,
              label);
  }
  rebuild(&w);
  for (int round = 0; round < 6; round++) {
    struct tally t = {0};
    int n = quad_query(w.root, (Box){{8, 8}, {40, 40}}, note, &t);
    printf("%d hits, depth %d: %s\n", n, depth(w.root), t.names);
    step(&w);
    if (round % 2)
      world_remove(&w, round * 3);
  }
  printf("%zu left\n", w.n);
  world_free(&w);
  return 0;
}
