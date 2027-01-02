// An ordered map on an AVL tree with links to the parents, whose insertion
// and removal call themselves.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct node {
  struct node *left, *right, *up;
  int key;
  int height, size;
  char *text;
} node;
typedef struct map {
  node *root;
} map;

static int height(const node *n) { return n ? n->height : 0; }
static int size(const node *n) { return n ? n->size : 0; }
static void update(node *n) {
  int a = height(n->left), b = height(n->right);
  n->height = (a > b ? a : b) + 1;
  n->size = size(n->left) + size(n->right) + 1;
}
static node *rotate_left(node *n) {
  node *r = n->right;
  n->right = r->left;
  if (n->right)
    n->right->up = n;
  r->up = n->up;
  r->left = n;
  n->up = r;
  update(n);
  update(r);
  return r;
}
static node *rotate_right(node *n) {
  node *l = n->left;
  n->left = l->right;
  if (n->left)
    n->left->up = n;
  l->up = n->up;
  l->right = n;
  n->up = l;
  update(n);
  update(l);
  return l;
}
static node *balance(node *n) {
  update(n);
  int d = height(n->left) - height(n->right);
  if (d > 1) {
    if (height(n->left->left) < height(n->left->right))
      n->left = rotate_left(n->left);
    return rotate_right(n);
  }
  if (d < -1) {
    if (height(n->right->right) < height(n->right->left))
      n->right = rotate_right(n->right);
    return rotate_left(n);
  }
  return n;
}
static node *insert(node *n, node *up, int key, const char *text, bool *added) {
  if (!n) {
    n = calloc(1, sizeof *n);
    if (!n || !(n->text = strdup(text)))
      abort();
    n->key = key;
    n->up = up;
    n->height = n->size = 1;
    *added = true;
    return n;
  }
  if (key < n->key) {
    n->left = insert(n->left, n, key, text, added);
  } else if (key > n->key) {
    n->right = insert(n->right, n, key, text, added);
  } else {
    char *t = strdup(text);
    if (!t)
      abort();
    free(n->text);
    n->text = t;
    return n;
  }
  return balance(n);
}
static node *take_first(node *n, node **first) {
  if (!n->left) {
    node *right = n->right;
    if (right)
      right->up = n->up;
    n->right = NULL;
    *first = n;
    return right;
  }
  n->left = take_first(n->left, first);
  return balance(n);
}
static node *erase(node *n, int key, bool *gone) {
  if (!n)
    return NULL;
  if (key < n->key) {
    n->left = erase(n->left, key, gone);
  } else if (key > n->key) {
    n->right = erase(n->right, key, gone);
  } else {
    node *left = n->left, *right = n->right, *up = n->up;
    *gone = true;
    free(n->text);
    free(n);
    if (!right) {
      if (left)
        left->up = up;
      return left;
    }
    node *first;
    right = take_first(right, &first);
    first->right = right;
    if (right)
      right->up = first;
    first->left = left;
    if (left)
      left->up = first;
    first->up = up;
    return balance(first);
  }
  return balance(n);
}
static bool map_set(map *m, int key, const char *text) {
  bool added = false;
  m->root = insert(m->root, NULL, key, text, &added);
  return added;
}
static bool map_del(map *m, int key) {
  bool gone = false;
  m->root = erase(m->root, key, &gone);
  return gone;
}
static node *first(node *n) {
  while (n && n->left)
    n = n->left;
  return n;
}
static node *next(node *n) {
  if (n->right)
    return first(n->right);
  while (n->up && n->up->right == n)
    n = n->up;
  return n->up;
}
static node *lower(const map *m, int key) {
  node *best = NULL;
  for (node *n = m->root; n;) {
    if (n->key >= key) {
      best = n;
      n = n->left;
    } else {
      n = n->right;
    }
  }
  return best;
}
static const node *nth(const map *m, int i) {
  const node *n = m->root;
  while (n) {
    int l = size(n->left);
    if (i == l)
      return n;
    if (i < l) {
      n = n->left;
    } else {
      i -= l + 1;
      n = n->right;
    }
  }
  return NULL;
}
static int check(const node *n, const node *up) {
  if (!n)
    return 0;
  if (n->up != up)
    return -1000;
  int a = check(n->left, n), b = check(n->right, n);
  if (abs(a - b) > 1 || n->height != (a > b ? a : b) + 1)
    return -1000;
  return (a > b ? a : b) + 1;
}
static void clear(node *n) {
  if (!n)
    return;
  clear(n->left);
  clear(n->right);
  free(n->text);
  free(n);
}

int main(void) {
  map m = {0};
  char text[16];
  for (int i = 0; i < 60; i++) {
    int k = i * 37 % 101;
    snprintf(text, sizeof text, "n%d", i);
    map_set(&m, k, text);
  }
  printf("%d nodes, height %d\n", size(m.root), check(m.root, NULL));
  int gone = 0;
  for (int k = 0; k < 101; k += 3)
    gone += map_del(&m, k);
  printf("%d gone, height %d\n", gone, check(m.root, NULL));
  for (const node *n = lower(&m, 40); n && n->key < 60; n = next((node *)n))
    printf("%d:%s ", n->key, n->text);
  const node *mid = nth(&m, size(m.root) / 2);
  printf("\nmid %d\n", mid ? mid->key : -1);
  /* Remove while walking. */
  for (node *n = first(m.root); n;) {
    int key = n->key;
    node *after = next(n);
    int go = after ? after->key : -1;
    if (key % 2)
      map_del(&m, key);
    n = go < 0 ? NULL : lower(&m, go);
  }
  printf("%d even, height %d:", size(m.root), check(m.root, NULL));
  for (node *n = first(m.root); n; n = next(n))
    printf(" %d", n->key);
  putchar('\n');
  clear(m.root);
  return 0;
}
