// A treap of weighted choices: insert, rotate, merge, take out.
// RUN: %convert %s
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct node {
  char *label;
  unsigned weight, sum;
  struct node *child[2];
} node;
typedef struct {
  node *root;
  uint32_t seed;
  int size;
} bag;

static unsigned sum(const node *n) { return n ? n->sum : 0; }
static void update(node *n) {
  n->sum = n->weight + sum(n->child[0]) + sum(n->child[1]);
}

static node *leaf(const char *label, unsigned weight) {
  node *n = calloc(1, sizeof *n);
  if (!n)
    return NULL;
  n->label = strdup(label);
  if (!n->label) {
    free(n);
    return NULL;
  }
  n->weight = n->sum = weight;
  return n;
}
static node *rotate(node *n, int side) {
  node *up = n->child[side];
  n->child[side] = up->child[!side];
  up->child[!side] = n;
  update(n);
  update(up);
  return up;
}
static node *insert(node *n, node *new) {
  if (!n)
    return new;
  int side = strcmp(new->label, n->label) > 0;
  n->child[side] = insert(n->child[side], new);
  update(n);
  if (n->child[side]->weight > n->weight)
    n = rotate(n, side);
  return n;
}
static node *merge(node *a, node *b) {
  if (!a)
    return b;
  if (!b)
    return a;
  if (a->weight >= b->weight) {
    a->child[1] = merge(a->child[1], b);
    update(a);
    return a;
  }
  b->child[0] = merge(a, b->child[0]);
  update(b);
  return b;
}
static node *remove_from(node *n, const char *label, node **gone) {
  if (!n)
    return NULL;
  int c = strcmp(label, n->label);
  if (c == 0) {
    node *rest = merge(n->child[0], n->child[1]);
    n->child[0] = n->child[1] = NULL;
    *gone = n;
    return rest;
  }
  n->child[c > 0] = remove_from(n->child[c > 0], label, gone);
  update(n);
  return n;
}
static void drop(node *n) {
  if (!n)
    return;
  drop(n->child[0]);
  drop(n->child[1]);
  free(n->label);
  free(n);
}
static int add(bag *b, const char *label, unsigned weight) {
  node *n = leaf(label, weight);
  if (!n)
    return -1;
  b->root = insert(b->root, n);
  return ++b->size;
}
static unsigned take(bag *b, const char *label) {
  node *gone = NULL;
  b->root = remove_from(b->root, label, &gone);
  if (!gone)
    return 0;
  unsigned weight = gone->weight;
  drop(gone);
  b->size--;
  return weight;
}
static const char *pick(const node *n, unsigned at) {
  while (n) {
    unsigned left = sum(n->child[0]);
    if (at < left) {
      n = n->child[0];
      continue;
    }
    at -= left;
    if (at < n->weight)
      return n->label;
    at -= n->weight;
    n = n->child[1];
  }
  return "none";
}
static uint32_t next(bag *b) {
  b->seed ^= b->seed << 13;
  b->seed ^= b->seed >> 17;
  b->seed ^= b->seed << 5;
  return b->seed;
}
static void print(const node *n, int depth) {
  if (!n)
    return;
  print(n->child[0], depth + 1);
  printf("%*s%s %u/%u\n", 2 * depth, "", n->label, n->weight, n->sum);
  print(n->child[1], depth + 1);
}
int main(void) {
  bag b = {.seed = 2463534242u};
  const char *names[] = {"oak", "elm", "ash", "fir", "yew", "box", "bay"};
  for (int i = 0; i < 7; i++)
    add(&b, names[i], (unsigned)(i * 5 % 7 + 1));
  print(b.root, 0);
  int hits[7] = {0};
  for (int i = 0; i < 2800; i++) {
    const char *s = pick(b.root, next(&b) % sum(b.root));
    for (int k = 0; k < 7; k++)
      hits[k] += !strcmp(s, names[k]);
  }
  for (int k = 0; k < 7; k++)
    printf("%s %d%s", names[k], hits[k], k < 6 ? ", " : "\n");
  unsigned yew = take(&b, "yew"), gum = take(&b, "gum");
  printf("%u %u, %d left of weight %u\n", yew, gum, b.size, sum(b.root));
  print(b.root, 0);
  printf("%s\n", pick(b.root, sum(b.root)));
  drop(b.root);
  return 0;
}
