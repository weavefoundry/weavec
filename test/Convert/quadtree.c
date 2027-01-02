// A quadtree whose points, with their labels, are passed by value: a
// function that stores one, itself or through a call of itself, says in its
// result whether it took it (RFC 0043, amendments 290 to 292).
// RUN: %convert %s
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LEAF = 4 };

struct point {
  double x, y;
  char *label;
};

struct box {
  double x0, y0, x1, y1;
};

struct quad {
  struct box box;
  struct quad *kids[4];
  struct point *points;
  int count;
  int capacity;
};

struct visitor {
  bool (*visit)(void *context, const struct point *p);
  void *context;
};

static struct quad *quad_new(struct box box) {
  struct quad *q = calloc(1, sizeof *q);
  if (q)
    q->box = box;
  return q;
}

static void quad_free(struct quad *q) {
  if (!q)
    return;
  for (int i = 0; i < 4; i++)
    quad_free(q->kids[i]);
  for (int i = 0; i < q->count; i++)
    free(q->points[i].label);
  free(q->points);
  free(q);
}

static struct box quarter(struct box b, int which) {
  double mx = (b.x0 + b.x1) / 2, my = (b.y0 + b.y1) / 2;
  return (struct box){which & 1 ? mx : b.x0, which & 2 ? my : b.y0,
                      which & 1 ? b.x1 : mx, which & 2 ? b.y1 : my};
}

static int which(const struct quad *q, double x, double y) {
  return (x >= (q->box.x0 + q->box.x1) / 2) | (y >= (q->box.y0 + q->box.y1) / 2)
                                                  << 1;
}

static bool put(struct quad *q, struct point p) {
  if (q->count == q->capacity) {
    int capacity = q->capacity ? q->capacity * 2 : 2;
    struct point *points =
        realloc(q->points, (size_t)capacity * sizeof *points);
    if (!points)
      return false;
    q->points = points;
    q->capacity = capacity;
  }
  q->points[q->count++] = p;
  return true;
}

static bool insert(struct quad *q, struct point p, int depth);

static bool split(struct quad *q, int depth) {
  for (int i = 0; i < 4; i++) {
    q->kids[i] = quad_new(quarter(q->box, i));
    if (!q->kids[i])
      return false;
  }
  while (q->count > 0) {
    struct point p = q->points[--q->count];
    if (!insert(q->kids[which(q, p.x, p.y)], p, depth + 1)) {
      free(p.label);
      return false;
    }
  }
  free(q->points);
  q->points = NULL;
  q->capacity = 0;
  return true;
}

static bool insert(struct quad *q, struct point p, int depth) {
  if (q->kids[0])
    return insert(q->kids[which(q, p.x, p.y)], p, depth + 1);
  if (q->count == LEAF && depth < 8) {
    if (!split(q, depth))
      return false;
    return insert(q, p, depth);
  }
  return put(q, p);
}

static bool add(struct quad *q, double x, double y, const char *label) {
  struct point p = {x, y, strdup(label)};
  if (!p.label)
    return false;
  if (!insert(q, p, 0)) {
    free(p.label);
    return false;
  }
  return true;
}

static int total(const struct quad *q) {
  int n = q->count;
  if (q->kids[0])
    for (int i = 0; i < 4; i++)
      n += total(q->kids[i]);
  return n;
}

static void merge(struct quad *q) {
  if (!q->kids[0] || total(q) > LEAF)
    return;
  for (int i = 0; i < 4; i++) {
    struct quad *kid = q->kids[i];
    for (int k = 0; k < kid->count; k++)
      if (put(q, kid->points[k]))
        kid->points[k].label = NULL;
    quad_free(kid);
    q->kids[i] = NULL;
  }
}

static bool take(struct quad *q, double x, double y) {
  if (q->kids[0]) {
    if (!take(q->kids[which(q, x, y)], x, y))
      return false;
    merge(q);
    return true;
  }
  for (int i = 0; i < q->count; i++)
    if (q->points[i].x == x && q->points[i].y == y) {
      free(q->points[i].label);
      q->points[i] = q->points[--q->count];
      return true;
    }
  return false;
}

static bool within(const struct quad *q, struct box b, struct visitor v) {
  if (q->box.x1 < b.x0 || q->box.x0 > b.x1 || q->box.y1 < b.y0 ||
      q->box.y0 > b.y1)
    return true;
  if (q->kids[0]) {
    for (int i = 0; i < 4; i++)
      if (!within(q->kids[i], b, v))
        return false;
    return true;
  }
  for (const struct point *p = q->points; p < q->points + q->count; p++)
    if (p->x >= b.x0 && p->x <= b.x1 && p->y >= b.y0 && p->y <= b.y1 &&
        !v.visit(v.context, p))
      return false;
  return true;
}

static double distance(const struct box *b, double x, double y) {
  double dx = x < b->x0 ? b->x0 - x : x > b->x1 ? x - b->x1 : 0;
  double dy = y < b->y0 ? b->y0 - y : y > b->y1 ? y - b->y1 : 0;
  return hypot(dx, dy);
}

static const struct point *nearest(const struct quad *q, double x, double y,
                                   const struct point *best) {
  if (best && distance(&q->box, x, y) >= hypot(best->x - x, best->y - y))
    return best;
  if (q->kids[0]) {
    int first = which(q, x, y);
    for (int i = 0; i < 4; i++)
      best = nearest(q->kids[first ^ i], x, y, best);
    return best;
  }
  for (int i = 0; i < q->count; i++) {
    const struct point *p = &q->points[i];
    if (!best || hypot(p->x - x, p->y - y) < hypot(best->x - x, best->y - y))
      best = p;
  }
  return best;
}

struct names {
  char text[128];
  int left;
};

static bool collect(void *context, const struct point *p) {
  struct names *n = context;
  size_t used = strlen(n->text);
  snprintf(n->text + used, sizeof n->text - used, "%s ", p->label);
  return --n->left > 0;
}

static int depth_of(const struct quad *q) {
  int deepest = 0;
  for (int i = 0; i < 4; i++)
    if (q->kids[i]) {
      int d = depth_of(q->kids[i]);
      if (d > deepest)
        deepest = d;
    }
  return deepest + 1;
}

int main(void) {
  struct quad *root = quad_new((struct box){0, 0, 64, 64});
  if (!root)
    return 1;
  unsigned seed = 7;
  double xs[40], ys[40];
  for (int i = 0; i < 40; i++) {
    seed = seed * 1103515245 + 12345;
    xs[i] = seed / 65536 % 64;
    seed = seed * 1103515245 + 12345;
    ys[i] = seed / 65536 % 64;
    char label[16];
    snprintf(label, sizeof label, "p%d", i);
    if (!add(root, xs[i], ys[i], label))
      break;
  }
  printf("%d points, %d deep\n", total(root), depth_of(root));
  struct names names = {"", 100};
  within(root, (struct box){10, 10, 30, 30}, (struct visitor){collect, &names});
  printf("in the box: %s\n", names.text);
  names = (struct names){"", 3};
  printf("%s", within(root, root->box, (struct visitor){collect, &names})
                   ? "all: "
                   : "some: ");
  puts(names.text);
  const struct point *p = nearest(root, 33, 33, NULL);
  printf("nearest %s (%g, %g)\n", p ? p->label : "none", p ? p->x : 0,
         p ? p->y : 0);
  int gone = 0;
  for (int i = 0; i < 37; i++)
    gone += take(root, xs[i], ys[i]);
  printf("%d gone, %d left, %d deep\n", gone, total(root), depth_of(root));
  p = nearest(root, 0, 0, NULL);
  printf("nearest %s\n", p ? p->label : "none");
  quad_free(root);
}
