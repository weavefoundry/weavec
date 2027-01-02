// a scene of shapes: each a tagged union, groups of them copied whole.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  double x, y;
} vec;
typedef enum { CIRCLE, POLYGON, LABEL, GROUP } shape_kind;
typedef struct shape shape;
typedef struct {
  shape *items;
  size_t n, cap;
} shape_list;
struct shape {
  shape_kind kind;
  int id;
  union {
    struct {
      vec center;
      double r;
    } circle;
    struct {
      vec *points;
      size_t n;
    } polygon;
    struct {
      vec at;
      char *text;
    } label;
    shape_list group;
  } as;
};
typedef struct {
  shape_list *states;
  int n, cap;
} history;

static void die(void) {
  fputs("out of memory\n", stderr);
  exit(1);
}
static void shape_clear(shape *s);
static void list_clear(shape_list *l) {
  for (size_t i = 0; i < l->n; i++)
    shape_clear(&l->items[i]);
  free(l->items);
  *l = (shape_list){0};
}
static void shape_clear(shape *s) {
  switch (s->kind) {
  case POLYGON:
    free(s->as.polygon.points);
    break;
  case LABEL:
    free(s->as.label.text);
    break;
  case GROUP:
    list_clear(&s->as.group);
    break;
  case CIRCLE:
    break;
  }
  memset(s, 0, sizeof *s);
}
static shape_list list_copy(const shape_list *l);
static shape shape_copy(const shape *s) {
  shape c = *s;
  switch (s->kind) {
  case POLYGON:
    c.as.polygon.points = malloc(s->as.polygon.n * sizeof(vec));
    if (!c.as.polygon.points)
      die();
    memcpy(c.as.polygon.points, s->as.polygon.points,
           s->as.polygon.n * sizeof(vec));
    break;
  case LABEL:
    c.as.label.text = strdup(s->as.label.text);
    if (!c.as.label.text)
      die();
    break;
  case GROUP:
    c.as.group = list_copy(&s->as.group);
    break;
  case CIRCLE:
    break;
  }
  return c;
}
static shape_list list_copy(const shape_list *l) {
  shape_list c = *l;
  c.cap = l->n ? l->n : 1;
  c.items = calloc(c.cap, sizeof *c.items);
  if (!c.items)
    die();
  for (size_t i = 0; i < l->n; i++)
    c.items[i] = shape_copy(&l->items[i]);
  return c;
}
static void list_add(shape_list *l, shape s) {
  if (l->n == l->cap) {
    size_t cap = l->cap ? l->cap * 2 : 2;
    shape *items = realloc(l->items, cap * sizeof *items);
    if (!items)
      die();
    l->items = items;
    l->cap = cap;
  }
  l->items[l->n++] = s;
}
static shape circle(int id, double x, double y, double r) {
  return (shape){.kind = CIRCLE, .id = id, .as.circle = {{x, y}, r}};
}
static shape label(int id, const char *text) {
  shape s = {.kind = LABEL, .id = id};
  s.as.label.text = strdup(text);
  if (!s.as.label.text)
    die();
  return s;
}
static shape polygon(int id, int sides) {
  shape s = {.kind = POLYGON, .id = id};
  s.as.polygon.points = malloc((size_t)sides * sizeof(vec));
  if (!s.as.polygon.points)
    die();
  s.as.polygon.n = (size_t)sides;
  for (int i = 0; i < sides; i++)
    s.as.polygon.points[i] = (vec){i, i % 2};
  return s;
}
static shape *find(shape_list *l, int id) {
  for (size_t i = 0; i < l->n; i++) {
    shape *s = &l->items[i];
    if (s->id == id)
      return s;
    if (s->kind == GROUP) {
      shape *in = find(&s->as.group, id);
      if (in)
        return in;
    }
  }
  return NULL;
}
static bool erase(shape_list *l, int id) {
  for (size_t i = 0; i < l->n; i++) {
    if (l->items[i].id == id) {
      shape_clear(&l->items[i]);
      memmove(&l->items[i], &l->items[i + 1],
              (l->n - i - 1) * sizeof *l->items);
      l->n--;
      return true;
    }
    if (l->items[i].kind == GROUP && erase(&l->items[i].as.group, id))
      return true;
  }
  return false;
}
static void save(history *h, const shape_list *l) {
  if (h->n == h->cap) {
    h->cap = h->cap ? h->cap * 2 : 2;
    h->states = realloc(h->states, (size_t)h->cap * sizeof *h->states);
    if (!h->states)
      die();
  }
  h->states[h->n++] = list_copy(l);
}
static bool undo(history *h, shape_list *l) {
  if (!h->n)
    return false;
  list_clear(l);
  *l = h->states[--h->n];
  return true;
}
static void print(const shape_list *l, int depth) {
  for (size_t i = 0; i < l->n; i++) {
    const shape *s = &l->items[i];
    printf("%*s%d ", depth * 2, "", s->id);
    switch (s->kind) {
    case CIRCLE:
      printf("circle %g,%g r%g\n", s->as.circle.center.x, s->as.circle.center.y,
             s->as.circle.r);
      break;
    case POLYGON:
      printf("polygon of %zu\n", s->as.polygon.n);
      break;
    case LABEL:
      printf("label \"%s\"\n", s->as.label.text);
      break;
    case GROUP:
      printf("group\n");
      print(&s->as.group, depth + 1);
      break;
    }
  }
}
int main(void) {
  shape_list scene = {0};
  history h = {0};
  shape g = {.kind = GROUP, .id = 10};
  list_add(&g.as.group, label(11, "inner"));
  list_add(&g.as.group, circle(12, 1, 2, 3));
  list_add(&scene, circle(1, 0, 0, 1));
  list_add(&scene, g);
  list_add(&scene, polygon(2, 5));
  save(&h, &scene);
  shape *l = find(&scene, 11);
  if (l && l->kind == LABEL) {
    free(l->as.label.text);
    l->as.label.text = strdup("edited");
    if (!l->as.label.text)
      die();
  }
  save(&h, &scene);
  bool gone = erase(&scene, 12), none = erase(&scene, 99);
  printf("%d %d\n", gone, none);
  print(&scene, 0);
  while (undo(&h, &scene)) {
    printf("-- undo\n");
    print(&scene, 0);
  }
  list_clear(&scene);
  for (int i = 0; i < h.n; i++)
    list_clear(&h.states[i]);
  free(h.states);
  return 0;
}
