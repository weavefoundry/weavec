// An octree of colors whose lightest cells are merged, with lists of the
// cells of each level.
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>

typedef struct cell {
  struct cell *parent;
  struct cell *kids[8];
  struct cell *prev, *next; /* in the list of its level */
  unsigned long r, g, b, n;
  int level, index;
} cell;
typedef struct tree {
  cell *root;
  cell *levels[7];
  int leaves, cells;
} tree;
typedef struct rgb {
  unsigned char r, g, b;
} rgb;

static void list_add(tree *t, cell *c) {
  c->prev = NULL;
  c->next = t->levels[c->level];
  if (c->next)
    c->next->prev = c;
  t->levels[c->level] = c;
}
static void list_remove(tree *t, cell *c) {
  if (c->prev)
    c->prev->next = c->next;
  else
    t->levels[c->level] = c->next;
  if (c->next)
    c->next->prev = c->prev;
  c->prev = c->next = NULL;
}
static cell *cell_new(tree *t, cell *parent, int level) {
  cell *c = calloc(1, sizeof *c);
  if (!c)
    return NULL;
  c->parent = parent;
  c->level = level;
  t->cells++;
  if (level == 6)
    t->leaves++;
  else
    list_add(t, c);
  return c;
}
static void cell_free(tree *t, cell *c) {
  if (!c)
    return;
  for (int i = 0; i < 8; i++)
    cell_free(t, c->kids[i]);
  if (c->level < 6 && (c->prev || t->levels[c->level] == c))
    list_remove(t, c);
  t->cells--;
  free(c);
}
static int octant(rgb p, int level) {
  int shift = 7 - level;
  return (p.r >> shift & 1) << 2 | (p.g >> shift & 1) << 1 | (p.b >> shift & 1);
}
static int insert(tree *t, rgb p) {
  if (!t->root && !(t->root = cell_new(t, NULL, 0)))
    return 0;
  cell *c = t->root;
  while (c->level < 6 && !(c->n && !c->prev && t->levels[c->level] != c)) {
    int i = octant(p, c->level);
    if (!c->kids[i]) {
      c->kids[i] = cell_new(t, c, c->level + 1);
      if (!c->kids[i])
        return 0;
    }
    c = c->kids[i];
  }
  c->r += p.r;
  c->g += p.g;
  c->b += p.b;
  c->n++;
  return 1;
}
static unsigned long weight(const cell *c) {
  unsigned long n = c->n;
  for (int i = 0; i < 8; i++)
    if (c->kids[i])
      n += weight(c->kids[i]);
  return n;
}
/* Makes a leaf of the lightest cell of the deepest level. */
static void merge(tree *t) {
  int level = 5;
  while (level > 0 && !t->levels[level])
    level--;
  cell *best = NULL;
  unsigned long least = 0;
  for (cell *c = t->levels[level]; c; c = c->next) {
    unsigned long n = weight(c);
    if (!best || n < least) {
      best = c;
      least = n;
    }
  }
  if (!best)
    return;
  for (int i = 0; i < 8; i++) {
    cell *kid = best->kids[i];
    if (!kid)
      continue;
    best->r += kid->r;
    best->g += kid->g;
    best->b += kid->b;
    best->n += kid->n;
    t->leaves--;
    best->kids[i] = NULL;
    cell_free(t, kid);
  }
  list_remove(t, best);
  t->leaves++;
}
static int palette(cell *c, rgb *out, int n) {
  if (!c)
    return n;
  if (c->n) {
    c->index = n;
    out[n++] = (rgb){(unsigned char)(c->r / c->n), (unsigned char)(c->g / c->n),
                     (unsigned char)(c->b / c->n)};
  }
  for (int i = 0; i < 8; i++)
    n = palette(c->kids[i], out, n);
  return n;
}
static int nearest(const tree *t, rgb p) {
  const cell *c = t->root;
  while (!c->n) {
    const cell *kid = c->kids[octant(p, c->level)];
    if (!kid)
      return -1;
    c = kid;
  }
  return c->index;
}
int main(void) {
  tree t = {0};
  rgb pixels[256], colors[300];
  for (int i = 0; i < 256; i++) {
    pixels[i] = (rgb){(unsigned char)(i * 3), (unsigned char)(i / 2 * 5),
                      (unsigned char)(255 - i)};
    if (!insert(&t, pixels[i]))
      break;
  }
  printf("%d leaves, %d cells\n", t.leaves, t.cells);
  while (t.leaves > 9)
    merge(&t);
  int n = palette(t.root, colors, 0);
  for (int i = 0; i < n; i++)
    printf("%02x%02x%02x ", colors[i].r, colors[i].g, colors[i].b);
  printf("| %d leaves, %d cells\n", t.leaves, t.cells);
  for (int i = 0; i < 256; i += 51)
    printf("%d ", nearest(&t, pixels[i]));
  printf("\n");
  cell_free(&t, t.root);
  printf("%d\n", t.cells);
  return 0;
}
