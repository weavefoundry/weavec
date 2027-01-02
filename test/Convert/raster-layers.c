// Layers, each with its pixels, and an undo stack of what was under each
// edit.
// RUN: %convert %s
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  int x, y;
} Point;
typedef struct Layer {
  char *name;
  int width, height;
  uint8_t *pixels;
  int visible;
} Layer;
typedef struct Edit {
  int layer, x, y, w, h;
  uint8_t *before;
  struct Edit *below;
} Edit;
typedef struct {
  int width, height;
  Layer **layers;
  int count, room;
  Edit *undo;
  int depth;
} Canvas;

static void die(const char *why) {
  fprintf(stderr, "%s\n", why);
  exit(1);
}
static void *need(void *p) {
  if (!p)
    die("out of memory");
  return p;
}

static Canvas *canvas_new(int w, int h) {
  Canvas *c = need(calloc(1, sizeof *c));
  c->width = w;
  c->height = h;
  return c;
}
static int canvas_layer(Canvas *c, const char *name) {
  if (c->count == c->room) {
    c->room = c->room ? c->room * 2 : 2;
    c->layers = need(realloc(c->layers, (size_t)c->room * sizeof *c->layers));
  }
  Layer *l = need(calloc(1, sizeof *l));
  l->name = need(strdup(name));
  l->width = c->width;
  l->height = c->height;
  l->pixels = need(calloc((size_t)c->width * (size_t)c->height, 1));
  l->visible = 1;
  c->layers[c->count] = l;
  return c->count++;
}
static uint8_t *at(Layer *l, int x, int y) {
  if (x < 0 || y < 0 || x >= l->width || y >= l->height)
    return NULL;
  return &l->pixels[y * l->width + x];
}
static void save(Canvas *c, int layer, int x, int y, int w, int h) {
  Edit *e = need(malloc(sizeof *e));
  *e = (Edit){layer, x, y, w, h, need(malloc((size_t)w * (size_t)h)), c->undo};
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++) {
      uint8_t *p = at(c->layers[layer], x + i, y + j);
      e->before[j * w + i] = p ? *p : 0;
    }
  c->undo = e;
  if (++c->depth > 4) {
    Edit *k = c->undo;
    while (k->below->below)
      k = k->below;
    free(k->below->before);
    free(k->below);
    k->below = NULL;
    c->depth--;
  }
}
static int undo(Canvas *c) {
  Edit *e = c->undo;
  if (!e)
    return 0;
  for (int j = 0; j < e->h; j++)
    for (int i = 0; i < e->w; i++) {
      uint8_t *p = at(c->layers[e->layer], e->x + i, e->y + j);
      if (p)
        *p = e->before[j * e->w + i];
    }
  c->undo = e->below;
  c->depth--;
  free(e->before);
  free(e);
  return 1;
}
static void rect(Canvas *c, int layer, int x, int y, int w, int h, uint8_t v) {
  save(c, layer, x, y, w, h);
  for (int j = y; j < y + h; j++)
    for (int i = x; i < x + w; i++) {
      uint8_t *p = at(c->layers[layer], i, j);
      if (p)
        *p = v;
    }
}
static int fill(Canvas *c, int layer, int x, int y, uint8_t v) {
  Layer *l = c->layers[layer];
  uint8_t *start = at(l, x, y);
  if (!start || *start == v)
    return 0;
  save(c, layer, 0, 0, c->width, c->height);
  uint8_t old = *start;
  int cap = 8, n = 0, filled = 0;
  Point *stack = need(malloc((size_t)cap * sizeof *stack));
  stack[n++] = (Point){x, y};
  while (n > 0) {
    Point p = stack[--n];
    uint8_t *q = at(l, p.x, p.y);
    if (!q || *q != old)
      continue;
    *q = v;
    filled++;
    if (n + 4 > cap) {
      cap *= 2;
      stack = need(realloc(stack, (size_t)cap * sizeof *stack));
    }
    static const Point steps[] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (size_t k = 0; k < sizeof steps / sizeof steps[0]; k++)
      stack[n++] = (Point){p.x + steps[k].x, p.y + steps[k].y};
  }
  free(stack);
  return filled;
}
static char *render(const Canvas *c) {
  size_t size = (size_t)(c->width + 1) * (size_t)c->height + 1;
  char *out = need(malloc(size)), *p = out;
  for (int y = 0; y < c->height; y++) {
    for (int x = 0; x < c->width; x++) {
      uint8_t v = 0;
      for (int i = 0; i < c->count; i++)
        if (c->layers[i]->visible && c->layers[i]->pixels[y * c->width + x])
          v = c->layers[i]->pixels[y * c->width + x];
      *p++ = v ? (char)v : '.';
    }
    *p++ = '\n';
  }
  *p = '\0';
  return out;
}
static void layer_free(Layer *l) {
  free(l->name);
  free(l->pixels);
  free(l);
}
static void remove_layer(Canvas *c, int i) {
  layer_free(c->layers[i]);
  memmove(&c->layers[i], &c->layers[i + 1],
          (size_t)(c->count - i - 1) * sizeof *c->layers);
  c->count--;
  Edit **e = &c->undo;
  while (*e) {
    if ((*e)->layer == i) {
      Edit *dead = *e;
      *e = dead->below;
      free(dead->before);
      free(dead);
      c->depth--;
    } else {
      if ((*e)->layer > i)
        (*e)->layer--;
      e = &(*e)->below;
    }
  }
}
static void canvas_free(Canvas *c) {
  for (int i = 0; i < c->count; i++)
    layer_free(c->layers[i]);
  free(c->layers);
  while (c->undo) {
    Edit *e = c->undo;
    c->undo = e->below;
    free(e->before);
    free(e);
  }
  free(c);
}
static void show(const char *what, const Canvas *c) {
  char *s = render(c);
  printf("%s (%d undo)\n%s", what, c->depth, s);
  free(s);
}
int main(void) {
  Canvas *c = canvas_new(12, 5);
  int back = canvas_layer(c, "back"), ink = canvas_layer(c, "ink"),
      top = canvas_layer(c, "top");
  rect(c, back, 1, 1, 9, 3, '-');
  rect(c, ink, 3, 0, 1, 5, '#');
  show("drawn", c);
  printf("filled %d\n", fill(c, back, 0, 0, '~'));
  rect(c, top, 9, 3, 6, 6, '*');
  rect(c, top, -2, -2, 3, 3, '@');
  show("more", c);
  undo(c);
  undo(c);
  show("undone", c);
  remove_layer(c, ink);
  show("removed", c);
  while (undo(c)) {
  }
  show("start", c);
  canvas_free(c);
  return 0;
}
