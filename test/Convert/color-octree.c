// RFC 0061 amendment 61 and RFC 0043 amendment 268: color quantization with
// an octree, whose nodes stand in a list for each level beside the tree that
// owns them.
//
// RUN: %convert %s

/* Color quantization with an octree: leaves are merged from lists by level
 * until the palette is small enough. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Node Node;
struct Node {
  bool leaf;
  uint32_t count, red, green, blue;
  int index;
  Node *kids[8];
  Node *next_reducible;
};
typedef struct {
  Node *root;
  Node *reducible[8];
  int leaves, max;
} Octree;
typedef struct {
  uint8_t r, g, b;
} Color;
typedef struct {
  int width, height;
  Color *pixels;
} Image;

static Node *node_new(Octree *t, int level) {
  Node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  if (level == 8) {
    n->leaf = true;
    t->leaves++;
  } else {
    n->next_reducible = t->reducible[level];
    t->reducible[level] = n;
  }
  return n;
}
static int branch(Color c, int level) {
  int shift = 7 - level;
  return ((c.r >> shift) & 1) << 2 | ((c.g >> shift) & 1) << 1 |
         ((c.b >> shift) & 1);
}
static void insert(Octree *t, Node **at, Color c, int level) {
  if (!*at)
    *at = node_new(t, level);
  Node *n = *at;
  if (n->leaf) {
    n->count++;
    n->red += c.r;
    n->green += c.g;
    n->blue += c.b;
  } else
    insert(t, &n->kids[branch(c, level)], c, level + 1);
}
static void reduce(Octree *t) {
  int level = 7;
  while (level > 0 && !t->reducible[level])
    level--;
  Node *n = t->reducible[level];
  if (!n)
    return;
  t->reducible[level] = n->next_reducible;
  int merged = 0;
  for (int i = 0; i < 8; i++) {
    Node *kid = n->kids[i];
    if (!kid)
      continue;
    n->red += kid->red;
    n->green += kid->green;
    n->blue += kid->blue;
    n->count += kid->count;
    free(kid);
    n->kids[i] = NULL;
    merged++;
  }
  n->leaf = true;
  t->leaves -= merged - 1;
}
static void palette_of(Node *n, Color *palette, int *count) {
  if (!n)
    return;
  if (n->leaf) {
    palette[*count] =
        (Color){n->red / n->count, n->green / n->count, n->blue / n->count};
    n->index = (*count)++;
    return;
  }
  for (int i = 0; i < 8; i++)
    palette_of(n->kids[i], palette, count);
}
static int lookup(const Node *n, Color c) {
  for (int level = 0; !n->leaf; level++)
    n = n->kids[branch(c, level)];
  return n->index;
}
static void node_free(Node *n) {
  if (!n)
    return;
  for (int i = 0; i < 8; i++)
    node_free(n->kids[i]);
  free(n);
}

static Image *image_new(int width, int height) {
  Image *image = malloc(sizeof *image);
  if (!image)
    return NULL;
  image->width = width;
  image->height = height;
  image->pixels = calloc((size_t)width * height, sizeof *image->pixels);
  if (!image->pixels) {
    free(image);
    return NULL;
  }
  return image;
}
static void image_free(Image *image) {
  if (image) {
    free(image->pixels);
    free(image);
  }
}
static uint8_t *quantize(const Image *image, int max, Color **palette,
                         int *used) {
  Octree t = {.max = max};
  size_t n = (size_t)image->width * image->height;
  for (size_t i = 0; i < n; i++) {
    insert(&t, &t.root, image->pixels[i], 0);
    while (t.leaves > t.max)
      reduce(&t);
  }
  Color *colors = calloc(t.leaves, sizeof *colors);
  uint8_t *out = malloc(n);
  if (!colors || !out) {
    free(colors);
    free(out);
    node_free(t.root);
    return NULL;
  }
  *used = 0;
  palette_of(t.root, colors, used);
  for (size_t i = 0; i < n; i++)
    out[i] = (uint8_t)lookup(t.root, image->pixels[i]);
  node_free(t.root);
  *palette = colors;
  return out;
}
int main(void) {
  Image *image = image_new(32, 24);
  if (!image)
    return 1;
  for (int y = 0; y < image->height; y++)
    for (int x = 0; x < image->width; x++)
      image->pixels[y * image->width + x] =
          (Color){x * 8, y * 10, (x * y) % 256};
  for (int max = 4; max <= 64; max *= 4) {
    Color *palette;
    int used;
    uint8_t *indexes = quantize(image, max, &palette, &used);
    if (!indexes) {
      image_free(image);
      return 1;
    }
    long error = 0;
    for (int i = 0; i < image->width * image->height; i++) {
      Color a = image->pixels[i], b = palette[indexes[i]];
      error += abs(a.r - b.r) + abs(a.g - b.g) + abs(a.b - b.b);
    }
    printf("%d: %d colors, first %d,%d,%d, error %ld\n", max, used,
           palette[0].r, palette[0].g, palette[0].b,
           error / (image->width * image->height));
    free(palette);
    free(indexes);
  }
  image_free(image);
  return 0;
}
